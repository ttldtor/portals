// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "../docs/examples/large_model_field/workbench.hpp"
#include <doctest.h>

#include <algorithm>
#include <utility>

namespace {
using namespace portals;
using namespace largeFieldGuide;

template <class T, class E> T take(std::expected<T, E> result) {
  REQUIRE(result);
  if constexpr (!std::is_void_v<T>) {
    return std::move(*result);
  }
}

/** @brief Immediate transport with a controlled frame clock; never waits on wall time. */
struct Terminal final : ApplicationReadyTerminal {
  SchedulerTime now{};
  CellSize dimensions{80, 28};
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
    return dimensions;
  }

  std::expected<void, TerminalError> submit(std::string bytes) override {
    CHECK(pending == 0);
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
  ui::Scene scene;

  explicit Fixture(bool light = false, int width = 80)
      : scene(makeWorkbench(state, light, {.clock = terminal.clock()})) {
    terminal.dimensions = {width, 28};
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
    CHECK_FALSE(take(scene.step()).finished);
  }

  void send(InputEvent input) {
    terminal.input = std::move(input);
    step();
  }

  void key(InputKey value) {
    send(KeyEvent{value});
  }

  void replace(std::string_view text) {
    take(state->nameControl.editor().focus());
    send(KeyEvent{InputKey::CHARACTER, U'a', {.control = true}});
    if (text.empty()) {
      key(InputKey::BACKSPACE);
    }
    for (unsigned char ch : text) {
      send(TextInputEvent{ch});
    }
  }

  std::string text() {
    return take(state->nameControl.editor().text().get());
  }

  Backend::Value accepted(std::size_t source, RowId row, std::string_view field = "name") {
    return take(state->backend->read(state->backend->sources[source].resource, row, field));
  }

  void quit() {
    terminal.input = KeyEvent{InputKey::F10};
    terminal.now += FRAME_STEP_MS;
    CHECK(take(scene.step()).finished);
    CHECK(terminal.closed);
  }
};
} // namespace

TEST_CASE("routed form apply and cancel publish exactly one field of the selected key") {
  for (const bool light : {false, true}) {
    CAPTURE(light);
    Fixture fixture(light);
    CHECK(fixture.state->backend->overrideCount() == 0);
    fixture.replace("Orion");
    CHECK(fixture.text() == "Orion");
    CHECK(fixture.accepted(0, Workbench::ENTRY).text == "Record 1");
    fixture.key(InputKey::F2);
    CHECK(fixture.accepted(0, Workbench::ENTRY).text == "Orion");
    CHECK(fixture.accepted(0, Workbench::ENTRY, "note").text == "Atlas note");
    CHECK(fixture.accepted(0, Workbench::NEAR_KEY).text == "Record 2");
    CHECK(fixture.accepted(1, Workbench::ENTRY).text == "Record 1");
    CHECK(fixture.state->backend->overrideCount() == 1);
    CHECK(take(fixture.state->status.text().get()).find("Published") != std::string::npos);
    fixture.replace("Unpublished");
    fixture.key(InputKey::F3);
    CHECK(fixture.text() == "Orion");
    fixture.quit();
  }
}

TEST_CASE("invalid input and an external conflict retain the visible candidate") {
  for (const bool light : {false, true}) {
    CAPTURE(light);
    Fixture fixture(light);
    fixture.replace("");
    fixture.key(InputKey::F2);
    CHECK(fixture.text().empty());
    CHECK(fixture.accepted(0, Workbench::ENTRY).text == "Record 1");
    CHECK(take(fixture.state->nameControl.validation()).status == FieldStatus::INVALID);
    fixture.replace("My draft");
    fixture.key(InputKey::F4);
    CHECK(fixture.accepted(0, Workbench::ENTRY).text == "External v2");
    fixture.key(InputKey::F2);
    CHECK(fixture.text() == "My draft");
    CHECK(fixture.accepted(0, Workbench::ENTRY).text == "External v2");
    CHECK(take(fixture.state->status.text().get()).find("Conflict") != std::string::npos);
    const auto receipts = fixture.state->edit.lastResult();
    REQUIRE(receipts);
    REQUIRE_FALSE(receipts->fields.empty());
    const auto nameReceipt = std::ranges::find_if(receipts->fields, [](const EditReceipt &receipt) {
      return receipt.target.field.name() == "name";
    });
    REQUIRE(nameReceipt != receipts->fields.end());
    CHECK(nameReceipt->status == EditStatus::CONFLICT);
    fixture.key(InputKey::F3);
    CHECK(fixture.text() == "External v2");
    fixture.quit();
  }
}

TEST_CASE("source switching restores drafts and remembered distant keys in the same mounted controls") {
  for (const bool light : {false, true}) {
    for (const int width : {64, 110}) {
      CAPTURE(light);
      CAPTURE(width);
      Fixture fixture(light, width);
      const auto editor = fixture.state->nameControl.editor().node();
      fixture.key(InputKey::F12);
      CHECK(fixture.text() == "Record 281474976710656");
      CHECK(take(fixture.state->caption.text().get()) == "Atlas | key 281474976710656");
      fixture.replace("Distant draft");
      fixture.key(InputKey::F6);
      CHECK(fixture.text() == "Record 1");
      CHECK(take(fixture.state->caption.text().get()) == "Boreal | key 1");
      fixture.key(InputKey::F8);
      fixture.replace("Boreal draft");
      fixture.key(InputKey::F5);
      CHECK(fixture.text() == "Distant draft");
      CHECK(take(fixture.state->caption.text().get()) == "Atlas | key 281474976710656");
      CHECK(take(fixture.state->navigation.currentRow()) == Workbench::DISTANT);
      CHECK(fixture.state->nameControl.editor().node() == editor);
      fixture.key(InputKey::F5);
      CHECK(fixture.text() == "Distant draft");
      fixture.key(InputKey::F6);
      CHECK(fixture.text() == "Boreal draft");
      CHECK(take(fixture.state->caption.text().get()) == "Boreal | key 2");
      fixture.key(InputKey::F9);
      CHECK(fixture.text() == "Boreal draft");
      const auto geometry = take(fixture.state->nameControl.editor().geometry());
      CHECK(geometry.valid);
      CHECK(geometry.surface.size().width > 0);
      CHECK(geometry.surface.size().width <= 78);
      CHECK(geometry.clip == geometry.surface);
      CHECK(fixture.state->backend->overrideCount() == 0);
      fixture.quit();
    }
  }
}

TEST_CASE("endpoint rejects foreign target qualification and source budget overflow without partial writes") {
  auto backend = std::make_shared<Backend>(Limits{96, 1});
  Endpoint endpoint(backend, "name");
  EditTarget target{backend->sources[0].resource,
                    checked(ModelResource::create()).identity,
                    Workbench::ENTRY,
                    checked(EditFieldKey::create("name")),
                    1,
                    1,
                    backend->sources[0].session};
  auto candidate = std::make_shared<const std::string>("Changed");
  auto foreign = target;
  foreign.sourceSession = backend->sources[1].session;
  CHECK(take(endpoint.submit({foreign, candidate})).status == EditStatus::CLOSED);
  foreign = target;
  foreign.field = checked(EditFieldKey::create("note"));
  CHECK(take(endpoint.submit({foreign, candidate})).status == EditStatus::REJECTED);
  CHECK(take(endpoint.submit({target, candidate})).status == EditStatus::ACCEPTED);
  CHECK(take(endpoint.submit({target, candidate})).status == EditStatus::CONFLICT);
  target.row = Workbench::NEAR_KEY;
  CHECK(take(endpoint.submit({target, candidate})).status == EditStatus::REJECTED);
  CHECK(take(backend->read(target.resource, target.row, "name")).text == "Record 2");
  CHECK(backend->overrideCount() == 1);
}
