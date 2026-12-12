// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include "docs/examples/large_model_field/workbench.hpp"

#include <cstdlib>
#include <iostream>
#include <source_location>
#include <utility>

namespace {
using namespace portals;
using namespace largeFieldGuide;

void require(bool condition, std::source_location where = std::source_location::current()) {
  if (!condition) {
    std::cerr << "installed large-model-field consumer failed at line " << where.line() << '\n';
    std::exit(1);
  }
}

template <class T, class E> T take(std::expected<T, E> result) {
  require(result.has_value());

  if constexpr (!std::is_void_v<T>) {
    return std::move(*result);
  }
}

struct Terminal final : ApplicationReadyTerminal {
  SchedulerTime now{};
  std::optional<InputEvent> input;
  std::size_t pending{};
  bool closed{};

  TerminalRead poll(std::stop_token) override {
    TerminalRead result;

    if (input) {
      result.events.push_back(std::move(*input));
      input.reset();
    } else {
      result.status = TerminalStatus::DEADLINE;
    }

    return result;
  }

  std::expected<CellSize, TerminalError> size() const override {
    return CellSize{80, 28};
  }

  std::expected<void, TerminalError> submit(std::string bytes) override {
    require(pending == 0);
    pending = bytes.size();
    return {};
  }

  TerminalWrite flushReady(std::stop_token) override {
    return {TerminalStatus::PROGRESS, std::exchange(pending, 0), 0, {}};
  }

  std::expected<void, TerminalError> close() noexcept override {
    closed = true;
    return {};
  }

  SchedulerClock clock() {
    return {[](void *context) noexcept {
              return static_cast<Terminal *>(context)->now;
            },
            this};
  }
};

struct Fixture {
  static constexpr SchedulerTime FRAME_STEP_MS = 50;
  Terminal terminal;
  std::shared_ptr<Workbench> state = std::make_shared<Workbench>();
  ui::Scene scene = makeWorkbench(state, false, {.clock = terminal.clock()});

  Fixture() {
    take(scene.start(terminal));
    step();
    take(state->nameControl.editor().focus());
  }

  ~Fixture() {
    (void)scene.quit();
    terminal.now += FRAME_STEP_MS;
    (void)scene.step();
  }

  void step() {
    terminal.now += FRAME_STEP_MS;
    require(!take(scene.step()).finished);
  }

  void send(InputEvent event) {
    terminal.input = std::move(event);
    step();
  }

  void key(InputKey value) {
    send(KeyEvent{value});
  }

  void replace(std::string_view text) {
    take(state->nameControl.editor().focus());
    send(KeyEvent{InputKey::CHARACTER, U'a', {.control = true}});
    for (unsigned char ch : text) {
      send(TextInputEvent{ch});
    }
  }

  std::string text() {
    return take(state->nameControl.editor().text().get());
  }

  Backend::Value accepted(std::size_t source, RowId row) {
    return take(state->backend->read(state->backend->sources[source].resource, row, "name"));
  }
};
} // namespace

int main() {
  Fixture fixture;

  fixture.replace("Orion");
  require(fixture.accepted(0, Workbench::ENTRY).text == "Record 1");
  fixture.key(InputKey::F2);
  require(fixture.accepted(0, Workbench::ENTRY).text == "Orion");

  fixture.replace("Draft");
  fixture.key(InputKey::F4);
  fixture.key(InputKey::F2);
  require(fixture.text() == "Draft");
  require(fixture.accepted(0, Workbench::ENTRY).text == "External v3");
  require(take(fixture.state->status.text().get()).find("Conflict") != std::string::npos);

  fixture.key(InputKey::F3);
  require(fixture.text() == "External v3");

  fixture.key(InputKey::F12);
  fixture.replace("Distant draft");

  fixture.key(InputKey::F6);
  fixture.replace("Other draft");

  fixture.key(InputKey::F5);
  require(fixture.text() == "Distant draft");
  require(take(fixture.state->navigation.currentRow()) == Workbench::DISTANT);

  fixture.key(InputKey::F6);
  require(fixture.text() == "Other draft");
}
