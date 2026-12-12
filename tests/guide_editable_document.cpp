// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "../docs/examples/editable_document/workbench.hpp"
#include <doctest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <fstream>
#include <functional>
#include <stdexcept>
#include <thread>
#include <type_traits>
#include <utility>

namespace {
using namespace portals;
using namespace std::chrono_literals;

template <class T, class E> T take(std::expected<T, E> value) {
  REQUIRE(value);

  if constexpr (!std::is_void_v<T>) {
    return std::move(*value);
  }
}

/** @brief Finite in-memory transport; drive runs on UI, and owns no worker executor. */
class FiniteTerminal final : public ApplicationTerminal {
public:
  std::function<std::optional<std::string>()> drive;
  bool closed{};
  bool timedOut{};

  TerminalRead read(TerminalDeadline deadline, std::stop_token stop) override {
    if (stop.stop_requested()) {
      return {TerminalStatus::STOPPED};
    }

    if (std::chrono::steady_clock::now() >= cutoff_) {
      timedOut = true;

      return {TerminalStatus::END_OF_INPUT};
    }

    auto next = drive ? drive() : std::optional<std::string>{};

    if (next) {
      bytes_ = std::move(*next);

      if (bytes_.empty()) {
        return {TerminalStatus::END_OF_INPUT};
      }

      return {TerminalStatus::PROGRESS, bytes_};
    }

    std::this_thread::sleep_until(std::min(deadline, std::chrono::steady_clock::now() + 1ms));

    return {TerminalStatus::DEADLINE};
  }

  std::expected<CellSize, TerminalError> size() const override {
    return CellSize{100, 24};
  }

  std::expected<void, TerminalError> submit(std::string bytes) override {
    pending_ = bytes.size();

    return {};
  }

  TerminalWrite flush(TerminalDeadline, std::stop_token) override {
    return {TerminalStatus::PROGRESS, std::exchange(pending_, 0), 0, {}};
  }

  std::expected<void, TerminalError> close() noexcept override {
    closed = true;

    return {};
  }

private:
  const TerminalDeadline cutoff_ = std::chrono::steady_clock::now() + 8s;
  std::string bytes_;
  std::size_t pending_{};
};

struct ColdFixture {
  std::shared_ptr<SourceBudget> budget = take(SourceBudget::create());
  std::shared_ptr<MemoryDocumentProvider> provider = std::make_shared<MemoryDocumentProvider>(
    std::make_shared<const std::string>("Replace this text.\nBoth views read the same model.\n"));
  std::shared_ptr<EditableDocument> model = take(EditableDocument::create(provider, budget));
};

struct StartupResult {
  std::optional<EditableDocumentObservation> observation;
  std::thread::id worker;
};

/** @brief Admit during configure, then use the real run dispatch and automatic pool. */
UiTask observeAfterDispatch(ui::AsyncContext context, std::shared_ptr<EditableDocument> model,
                            std::shared_ptr<StartupResult> result, std::shared_ptr<std::atomic<int>> entries) {
  auto dispatch = co_await context.after(0ms);

  if (!dispatch) {
    co_return std::unexpected(dispatch.error());
  }

  auto reply = co_await context.background<StartupResult>(
    std::make_shared<const int>(0), [model = std::move(model), entries](const int &, std::stop_token stop) {
      ++*entries;

      StartupResult value;
      auto observed = model->observe(stop);

      value.worker = std::this_thread::get_id();

      if (observed) {
        value.observation = *observed;
      }

      return std::make_shared<const StartupResult>(std::move(value));
    });

  if (!reply) {
    co_return std::unexpected(reply.error());
  }

  *result = **reply;
  ui::quit();

  co_return {};
}
} // namespace

TEST_CASE("configure defers observation until ordinary runApp owns its automatic pool") {
  ColdFixture fixture;
  FiniteTerminal terminal;
  auto result = std::make_shared<StartupResult>();
  auto entries = std::make_shared<std::atomic<int>>(0);
  ui::Ref<Button> recover;
  bool coldPool{};
  bool admitted{};

  auto scene = ui::scene(ui::button(recover, "Recover")) |
               ui::onClick(recover, ui::async(observeAfterDispatch, fixture.model, result, entries));

  scene.configure([&](ManagedScene &, Application &application) {
    coldPool = application.background() == nullptr;
    admitted = recover.activate().result().has_value();
  });

  const auto status = scene.runApp(terminal);

  CHECK(status == 0);
  CHECK(coldPool);
  CHECK(admitted);
  CHECK(terminal.closed);
  CHECK_FALSE(terminal.timedOut);
  CHECK(*entries == 1);
  CHECK(result->observation.has_value());
  CHECK(result->worker != std::thread::id{});
  CHECK(result->worker != std::this_thread::get_id());
}

TEST_CASE("closing the configured scene before first dispatch starts no worker") {
  ColdFixture fixture;
  auto result = std::make_shared<StartupResult>();
  auto entries = std::make_shared<std::atomic<int>>(0);
  bool admitted{};

  {
    ui::Ref<Button> recover;
    auto scene = ui::scene(ui::button(recover, "Recover")) |
                 ui::onClick(recover, ui::async(observeAfterDispatch, fixture.model, result, entries));

    scene.configure([&](ManagedScene &, Application &application) {
      CHECK(application.background() == nullptr);
      admitted = recover.activate().result().has_value();
    });
    take(scene.prepareChecked());
  }

  CHECK(admitted);
  CHECK(*entries == 0);
  CHECK_FALSE(result->observation.has_value());
}

TEST_CASE("workbench Prepare Commit Undo Redo publish real revisions to both readers") {
  ColdFixture fixture;
  FiniteTerminal terminal;
  auto session = std::make_shared<editableGuide::Session>();
  auto state = std::make_shared<editableGuide::WorkbenchUi>();

  session->model = fixture.model;

  auto scene = editableGuide::makeWorkbench(session, ui::document(fixture.model, fixture.budget), state);
  std::uint64_t initial{};
  std::uint64_t committed{};
  std::uint64_t undone{};
  bool prepared{};
  bool convergedCommit{};
  bool convergedUndo{};
  bool convergedRedo{};
  int stage{};
  auto stageEnd = std::chrono::steady_clock::now() + 1s;

  terminal.drive = [&]() -> std::optional<std::string> {
    auto a = state->viewA.status();
    auto b = state->viewB.status();
    const bool ready = state->observation && !state->busy && a && b && !a->preparing && !b->preparing && !a->error &&
                       !b->error && a->revision == b->revision;
    const bool expired = std::chrono::steady_clock::now() >= stageEnd;

    if (stage == 0 && (ready || expired)) {
      initial = ready ? a->revision.dataRevision : 0;
      stage = 1;
      stageEnd = std::chrono::steady_clock::now() + 1s;

      return "\x1bOQ"; // F2: Prepare.
    }

    if (stage == 1 && (state->prepared || expired)) {
      prepared = state->prepared;
      stage = 2;
      stageEnd = std::chrono::steady_clock::now() + 1s;

      return "\x1bOR"; // F3: Commit.
    }

    if (stage == 2 && ((ready && a->revision.dataRevision > initial) || expired)) {
      convergedCommit = ready && a->revision.dataRevision > initial;
      committed = ready ? a->revision.dataRevision : 0;
      stage = 3;
      stageEnd = std::chrono::steady_clock::now() + 1s;

      return "\x1a"; // Ctrl+Z: Undo.
    }

    if (stage == 3 && ((ready && a->revision.dataRevision > committed) || expired)) {
      convergedUndo = ready && a->revision.dataRevision > committed;
      undone = ready ? a->revision.dataRevision : 0;
      stage = 4;
      stageEnd = std::chrono::steady_clock::now() + 1s;

      return "\x19"; // Ctrl+Y: Redo.
    }

    if (stage == 4 && ((ready && a->revision.dataRevision > undone) || expired)) {
      convergedRedo = ready && a->revision.dataRevision > undone;
      stage = 5;

      return std::string{};
    }

    return {};
  };

  const auto status = scene.runApp(terminal);

  CHECK(status == 0);
  CHECK(terminal.closed);
  CHECK_FALSE(terminal.timedOut);
  CHECK(initial != 0);
  CHECK(prepared);
  CHECK(convergedCommit);
  CHECK(convergedUndo);
  CHECK(convergedRedo);
  CHECK(session->accepted.has_value());
}

namespace {
struct CooperativeGate {
  std::atomic<bool> armed{};
  std::atomic<bool> entered{};
  std::mutex mutex;
  std::condition_variable_any changed;

  void wait(std::stop_token stop) {
    if (!armed.load()) {
      return;
    }

    entered = true;

    std::unique_lock lock(mutex);

    changed.wait(lock, stop, [] {
      return false;
    });
  }
};

struct WorkbenchFixture {
  std::shared_ptr<SourceBudget> budget = take(SourceBudget::create());
  std::shared_ptr<editableGuide::ControlledProvider> provider;
  std::shared_ptr<EditableDocument> model;
  std::shared_ptr<editableGuide::Session> session = std::make_shared<editableGuide::Session>();
  std::shared_ptr<editableGuide::BindingCatalog> catalog = std::make_shared<editableGuide::BindingCatalog>();
  ui::DocumentSource source;

  explicit WorkbenchFixture(editableGuide::ControlledProvider::ReadHook hook = {},
                            std::string text = std::string(editableGuide::FIXTURE_TEXT))
      : provider(std::make_shared<editableGuide::ControlledProvider>(std::move(text), std::move(hook))),
        model(take(EditableDocument::create(provider, budget))), source(ui::document(model, budget)) {
    auto second = take(EditableDocument::create(provider, budget));

    session->model = model;
    session->sources = {model, second};
    session->controlled = provider;
    catalog->budget = budget;
    catalog->controlled = provider;
    catalog->bindings = {{1, 0, source}, {2, 1, ui::document(second, budget)}};
  }

  std::shared_ptr<editableGuide::WorkbenchUi> state() const {
    auto result = std::make_shared<editableGuide::WorkbenchUi>();

    result->catalog = catalog;

    return result;
  }
};

bool bothReady(const editableGuide::WorkbenchUi &state) {
  const auto a = state.viewA.status();
  const auto b = state.viewB.status();

  return state.observation && !state.busy && !state.needsReconcile && a && b && !a->preparing && !b->preparing &&
         !a->error && !b->error && a->revision == b->revision &&
         a->revision.dataRevision == state.observation->version.revision;
}
} // namespace

TEST_CASE("closing while real preparation is pending cancels and joins its owned worker") {
  auto gate = std::make_shared<CooperativeGate>();
  WorkbenchFixture fixture([gate](std::stop_token stop) {
    gate->wait(stop);
  });
  auto state = fixture.state();
  FiniteTerminal terminal;
  bool started{};

  terminal.drive = [&]() -> std::optional<std::string> {
    if (!started && bothReady(*state)) {
      started = true;
      gate->armed = true;

      return "\x1bOQ";
    }

    if (gate->entered) {
      return std::string{};
    }

    return {};
  };

  auto scene = editableGuide::makeWorkbench(fixture.session, fixture.source, state);
  const auto status = scene.runApp(terminal);

  CHECK(status == 0);
  CHECK(terminal.closed);
  CHECK_FALSE(terminal.timedOut);
  CHECK(started);
  CHECK(gate->entered);
  CHECK_FALSE(state->mounted);
  CHECK_FALSE(state->busy);
  REQUIRE(fixture.session->accepted);
  CHECK_FALSE(fixture.session->accepted->changed);
  CHECK(fixture.session->accepted->version.revision == 1);
}

TEST_CASE("removing the pending action owner suppresses continuation and permits reconciliation") {
  auto gate = std::make_shared<CooperativeGate>();
  WorkbenchFixture fixture([gate](std::stop_token stop) {
    gate->wait(stop);
  });
  auto state = fixture.state();
  FiniteTerminal terminal;
  Application *application{};
  bool started{};
  bool removed{};
  bool reconciled{};
  bool sentReconcile{};

  terminal.drive = [&]() -> std::optional<std::string> {
    if (!started && bothReady(*state)) {
      started = true;
      gate->armed = true;

      return "\x1bOQ";
    }

    if (!removed && gate->entered) {
      take(application->tree().remove(state->prepare.node()));
      removed = true;
      gate->armed = false;

      return {};
    }

    if (removed && !state->busy && !sentReconcile) {
      sentReconcile = true;

      return "\x1b[15~"; // F5: worker reconciliation, not a local rollback.
    }

    if (sentReconcile && bothReady(*state)) {
      reconciled = true;

      return std::string{};
    }

    return {};
  };

  auto scene = editableGuide::makeWorkbench(fixture.session, fixture.source, state);

  scene.configure([&](ManagedScene &, Application &app) {
    application = &app;
  });

  const auto status = scene.runApp(terminal);

  CHECK(status == 0);
  CHECK(terminal.closed);
  CHECK_FALSE(terminal.timedOut);
  CHECK(removed);
  CHECK(reconciled);
  CHECK_FALSE(state->busy);
  CHECK(state->observation->version.revision == 1);
}

TEST_CASE("accepted commit survives discarded completion and a new mount reconciles both views") {
  WorkbenchFixture fixture;
  auto acceptedGate = std::make_shared<CooperativeGate>();

  acceptedGate->armed = true;
  fixture.session->afterAccept = [acceptedGate](std::stop_token stop) {
    acceptedGate->wait(stop);
  };

  auto oldState = fixture.state();
  FiniteTerminal firstTerminal;
  int stage{};
  std::uint64_t displayedBeforeClose{};

  firstTerminal.drive = [&]() -> std::optional<std::string> {
    if (stage == 0 && bothReady(*oldState)) {
      stage = 1;

      return "\x1bOQ";
    }

    if (stage == 1 && oldState->prepared && !oldState->busy) {
      stage = 2;
      displayedBeforeClose = oldState->observation->version.revision;

      return "\x1bOR";
    }

    if (acceptedGate->entered) {
      return std::string{};
    }

    return {};
  };

  {
    auto first = editableGuide::makeWorkbench(fixture.session, fixture.source, oldState);

    CHECK(first.runApp(firstTerminal) == 0);
  }

  REQUIRE(acceptedGate->entered);
  REQUIRE(fixture.session->accepted);
  CHECK(fixture.session->accepted->changed);
  CHECK(fixture.session->accepted->version.revision > displayedBeforeClose);
  CHECK_FALSE(oldState->mounted);
  CHECK(oldState->observation->version.revision == displayedBeforeClose);
  CHECK_FALSE(firstTerminal.timedOut);

  fixture.session->afterAccept = {};

  auto newState = fixture.state();
  FiniteTerminal secondTerminal;
  bool reconciled{};

  // Copy the scalar accepted version after the first pool joined. The UI driver
  // does not access mutable session state while the new pool is active.
  const auto acceptedVersion = fixture.session->accepted->version;

  secondTerminal.drive = [&]() -> std::optional<std::string> {
    if (bothReady(*newState)) {
      reconciled = newState->observation->version == acceptedVersion;

      return std::string{};
    }

    return {};
  };

  auto second = editableGuide::makeWorkbench(fixture.session, fixture.source, newState);

  CHECK(second.runApp(secondTerminal) == 0);
  CHECK(secondTerminal.closed);
  CHECK_FALSE(secondTerminal.timedOut);
  CHECK(reconciled);
  CHECK(newState->observation->dirty);
  CHECK(oldState->observation->version.revision == displayedBeforeClose);
}

TEST_CASE("source switching retires preparation and controlled conflict recovers after both reader errors") {
  bool reconcileFirst{};

  SUBCASE("ordinary F8 after the reported reader errors") {
  }

  SUBCASE("explicit F5 observes the broken source before F8") {
    reconcileFirst = true;
  }

  WorkbenchFixture fixture;
  auto state = fixture.state();
  FiniteTerminal terminal;
  ManagedScene *owner{};
  int stage{};
  bool conflict{};
  bool bothReadersFailed{};
  bool blockedByProjection{};
  bool reconciledBrokenSource{};
  bool recovered{};
  bool rejected{};
  bool staleReported{};
  auto actionEnd = std::chrono::steady_clock::now() + 8s;

  terminal.drive = [&]() -> std::optional<std::string> {
    const auto a = state->viewA.status();
    const auto b = state->viewB.status();
    const bool readersFailed = a && b && a->error && b->error && !a->preparing && !b->preparing;

    if (stage == 0 && bothReady(*state)) {
      stage = 1;

      return "\x1bOQ";
    }

    if (stage == 1 && state->prepared && !state->busy) {
      stage = 2;

      return "\x1b[17~"; // F6: Custom.
    }

    if (stage == 2 && state->source == 1 && bothReady(*state)) {
      CHECK_FALSE(state->prepared);
      stage = 3;

      return "\x1b[18~"; // F7: controlled provider revision change.
    }

    if (stage == 3 && !state->busy && state->observation && state->observation->sourceFailure && readersFailed) {
      conflict = !state->failure.empty();
      bothReadersFailed = true;
      blockedByProjection = state->needsReconcile;
      actionEnd = std::chrono::steady_clock::now() + 150ms;
      stage = reconcileFirst ? 4 : 5;

      return reconcileFirst ? "\x1b[15~" : "\x1b[19~";
    }

    if (stage == 4 && !state->busy && readersFailed && std::chrono::steady_clock::now() >= actionEnd) {
      reconciledBrokenSource = !state->needsReconcile && state->observation && state->observation->sourceFailure;
      stage = 5;
      actionEnd = std::chrono::steady_clock::now() + 150ms;

      return "\x1b[19~";
    }

    if (stage == 5 && state->generation > 2 && bothReady(*state)) {
      recovered = !state->observation->sourceFailure && !state->observation->dirty;
      CHECK_FALSE(state->prepared);
      CHECK(state->viewA.status()->byteOffset == 0);
      CHECK(state->viewB.status()->byteOffset == 0);
      stage = 6;
      actionEnd = std::chrono::steady_clock::now() + 150ms;

      // Real managed-diagnostic delivery exercises the observer boundary after
      // rebinding. These faults contain no mutation or precomputed edit outcome.
      ManagedError oldReader{ManagedPhase::PREPARE, state->viewA.node().id(), TreeError::INVALID_ARGUMENT, {}, {}};

      oldReader.source = SourceError::REVISION_CHANGED;
      take(owner->reportError(oldReader));

      ManagedError foreignReader{
        ManagedPhase::PREPARE, state->replacement.node().id(), TreeError::INVALID_ARGUMENT, {}, {}};

      foreignReader.source = SourceError::REVISION_CHANGED;
      take(owner->reportError(foreignReader));
      staleReported = true;

      return {};
    }

    if (stage == 5 && !state->busy && state->needsReconcile && std::chrono::steady_clock::now() >= actionEnd) {
      rejected = true;

      return std::string{};
    }

    if (stage == 6 && std::chrono::steady_clock::now() >= actionEnd) {
      return std::string{};
    }

    return {};
  };

  auto scene = editableGuide::makeWorkbench(fixture.session, fixture.source, state);

  scene.configure([&](ManagedScene &managed) {
    owner = &managed;
  });

  CHECK(scene.runApp(terminal) == 0);
  CHECK(terminal.closed);
  CHECK_FALSE(terminal.timedOut);
  CHECK(conflict);
  CHECK(bothReadersFailed);
  INFO("reader error gated model actions: ", blockedByProjection);
  INFO("recovery rejected: ", rejected);
  INFO("final failure: ", state->failure);
  CHECK_FALSE(blockedByProjection);
  CHECK_FALSE(rejected);
  CHECK(recovered);
  CHECK(staleReported);
  CHECK_FALSE(state->needsReconcile);
  CHECK(state->failure.empty());

  if (reconcileFirst) {
    CHECK(reconciledBrokenSource);
  }

  CHECK(fixture.catalog->bindings.size() == 2);
}

TEST_CASE("reconciliation retains nonzero reading places after temporary mapping backpressure") {
  std::string text(editableGuide::FIXTURE_TEXT);

  for (int line = 0; line < 80; ++line) {
    text += "Row " + std::to_string(line) + ": a bounded viewport reads only its current window.\n";
  }

  const auto originalA = text.find("Row 20:");
  const auto originalB = text.find("Row 35:");
  constexpr std::size_t REPLACEMENT_DELTA = std::string_view("replacement").size() - std::string_view("Replace").size();
  WorkbenchFixture fixture({}, text);
  auto state = fixture.state();
  FiniteTerminal terminal;
  std::optional<SourceCredit> held;
  std::atomic<bool> reservationAttempted{};
  bool reserved{};
  bool prepared{};
  bool accepted{};
  bool reconciled{};
  std::uint64_t initialRevision{};
  std::uint64_t returnedA{};
  std::uint64_t returnedB{};
  int stage{};

  fixture.session->afterAccept = [&](std::stop_token) {
    for (int attempt = 0; attempt < 100; ++attempt) {
      const auto usage = fixture.budget->usage();
      const auto capacity = fixture.budget->options().maxBytes;
      auto credit = fixture.budget->reserve({capacity - usage.bytes, 0, 0, 0});

      if (credit) {
        held = std::move(*credit);
        reserved = true;
        break;
      }
    }

    reservationAttempted.store(true, std::memory_order_release);
  };

  terminal.drive = [&]() -> std::optional<std::string> {
    if (stage == 0 && bothReady(*state)) {
      take(state->viewA.seekByte(originalA));
      take(state->viewB.seekByte(originalB));
      stage = 1;

      return {};
    }

    if (stage == 1 && bothReady(*state) && state->viewA.status()->byteOffset == originalA &&
        state->viewB.status()->byteOffset == originalB) {
      initialRevision = state->observation->version.revision;
      stage = 2;

      return "\x1bOQ"; // F2: Prepare.
    }

    if (stage == 2 && state->prepared && !state->busy) {
      prepared = true;
      stage = 3;

      return "\x1bOR"; // F3: Commit; hold root capacity after acceptance.
    }

    if (stage == 3 && reservationAttempted.load(std::memory_order_acquire) && !state->busy) {
      {
        std::lock_guard lock(fixture.session->gate);

        accepted = fixture.session->accepted && fixture.session->accepted->version.revision > initialRevision;
      }

      held.reset();
      stage = 4;

      return {};
    }

    if (stage == 4 && (bothReady(*state) || (!state->busy && state->needsReconcile))) {
      stage = 5;

      return "\x1b[15~"; // F5: Reconcile once capacity is available again.
    }

    if (stage == 5 && bothReady(*state)) {
      reconciled = true;
      returnedA = state->viewA.status()->byteOffset;
      returnedB = state->viewB.status()->byteOffset;

      return std::string{};
    }

    return {};
  };

  auto scene = editableGuide::makeWorkbench(fixture.session, fixture.source, state);

  CHECK(scene.runApp(terminal) == 0);
  CHECK(terminal.closed);
  CHECK_FALSE(terminal.timedOut);
  CHECK(prepared);
  CHECK(reservationAttempted.load());
  CHECK(reserved);
  CHECK(accepted);
  CHECK(reconciled);
  CHECK(returnedA == originalA + REPLACEMENT_DELTA);
  CHECK(returnedB == originalB + REPLACEMENT_DELTA);
}

TEST_CASE("switching sources restores two independent nonzero qualified reading places") {
  std::string text(editableGuide::FIXTURE_TEXT);

  for (int line = 0; line < 80; ++line) {
    text += "Row " + std::to_string(line) + ": a bounded viewport reads only its current window.\n";
  }

  const auto originalA = text.find("Row 20:");
  const auto originalB = text.find("Row 35:");
  const auto alternateA = text.find("Row 5:");
  const auto alternateB = text.find("Row 7:");
  WorkbenchFixture fixture({}, text);
  auto state = fixture.state();
  FiniteTerminal terminal;
  int stage{};
  bool firstPositioned{};
  bool alternatePositioned{};
  std::uint64_t returnedA{};
  std::uint64_t returnedB{};

  terminal.drive = [&]() -> std::optional<std::string> {
    if (stage == 0 && bothReady(*state)) {
      take(state->viewA.seekByte(originalA));
      take(state->viewB.seekByte(originalB));
      stage = 1;

      return {};
    }

    if (stage == 1 && bothReady(*state) && state->viewA.status()->byteOffset == originalA &&
        state->viewB.status()->byteOffset == originalB) {
      firstPositioned = true;
      stage = 2;

      return "\x1b[17~";
    }

    if (stage == 2 && state->source == 1 && bothReady(*state)) {
      take(state->viewA.seekByte(alternateA));
      take(state->viewB.seekByte(alternateB));
      stage = 3;

      return {};
    }

    if (stage == 3 && bothReady(*state) && state->viewA.status()->byteOffset == alternateA &&
        state->viewB.status()->byteOffset == alternateB) {
      alternatePositioned = true;
      stage = 4;

      return "\x1b[17~";
    }

    if (stage == 4 && state->source == 0 && bothReady(*state)) {
      returnedA = state->viewA.status()->byteOffset;
      returnedB = state->viewB.status()->byteOffset;

      return std::string{};
    }

    return {};
  };

  auto scene = editableGuide::makeWorkbench(fixture.session, fixture.source, state);

  CHECK(scene.runApp(terminal) == 0);
  CHECK(terminal.closed);
  CHECK_FALSE(terminal.timedOut);
  CHECK(firstPositioned);
  CHECK(alternatePositioned);
  CHECK(returnedA == originalA);
  CHECK(returnedB == originalB);
}

TEST_CASE("F4 cancels pending proof without closing the workbench or publishing bytes") {
  auto gate = std::make_shared<CooperativeGate>();
  WorkbenchFixture fixture([gate](std::stop_token stop) {
    gate->wait(stop);
  });
  auto state = fixture.state();
  FiniteTerminal terminal;
  int stage{};
  bool resumed{};

  terminal.drive = [&]() -> std::optional<std::string> {
    if (stage == 0 && bothReady(*state)) {
      stage = 1;
      gate->armed = true;

      return "\x1bOQ";
    }

    if (stage == 1 && gate->entered) {
      stage = 2;
      gate->armed = false;

      return "\x1bOS"; // F4 requests stop through the existing action route.
    }

    if (stage == 2 && bothReady(*state)) {
      resumed = state->observation->version.revision == 1 && !state->prepared;

      return std::string{};
    }

    return {};
  };

  auto scene = editableGuide::makeWorkbench(fixture.session, fixture.source, state);

  CHECK(scene.runApp(terminal) == 0);
  CHECK(terminal.closed);
  CHECK_FALSE(terminal.timedOut);
  CHECK(gate->entered);
  CHECK(resumed);
  CHECK_FALSE(state->busy);
}

TEST_CASE("visible delivery failure reconciles an already accepted commit on the same mount") {
  WorkbenchFixture fixture;
  auto state = fixture.state();
  FiniteTerminal terminal;
  auto threw = std::make_shared<std::atomic<bool>>(false);

  fixture.session->afterAccept = [threw](std::stop_token) {
    *threw = true;

    throw std::runtime_error("receipt observer failed after acceptance");
  };

  int stage{};
  std::uint64_t before{};
  bool reconciled{};

  terminal.drive = [&]() -> std::optional<std::string> {
    if (stage == 0 && bothReady(*state)) {
      stage = 1;
      before = state->observation->version.revision;

      return "\x1bOQ";
    }

    if (stage == 1 && state->prepared && !state->busy) {
      stage = 2;

      return "\x1bOR";
    }

    if (stage == 2 && threw->load() && bothReady(*state) && state->observation->version.revision > before) {
      reconciled = state->observation->dirty && !state->failure.empty();

      return std::string{};
    }

    return {};
  };

  auto scene = editableGuide::makeWorkbench(fixture.session, fixture.source, state);
  const auto status = scene.runApp(terminal);

  // The background delivery failure is handled by the live action and its
  // reconciliation; successful recovery keeps the ordinary runner status zero.
  CHECK(status == 0);
  CHECK(terminal.closed);
  CHECK_FALSE(terminal.timedOut);
  CHECK(threw->load());
  CHECK(reconciled);
  REQUIRE(fixture.session->accepted);
  CHECK(fixture.session->accepted->changed);
  CHECK(fixture.session->accepted->version == state->observation->version);
}

TEST_CASE("Prepare rejects a captured selection changed without a byte revision change") {
  WorkbenchFixture fixture;
  auto state = fixture.state();
  FiniteTerminal terminal;
  auto changed = std::make_shared<bool>(false);
  int stage{};
  bool refused{};
  bool done{};
  auto actionEnd = std::chrono::steady_clock::now() + 8s;
  using Outcome = std::expected<EditableDocumentReceipt, EditableDocumentError>;

  auto scene = editableGuide::makeWorkbench(fixture.session, fixture.source, state);

  scene | ui::onKey("F9", ui::async([state, model = fixture.model, changed](ui::AsyncContext context) -> UiTask {
                      const auto version = state->observation->version;
                      auto reply = co_await context.background<Outcome>(
                        std::make_shared<const EditableDocumentVersion>(version),
                        [model](const EditableDocumentVersion &expected, std::stop_token stop) {
                          const std::array changes{EditableTextReplacement{0, 7, "Replace"}};
                          auto prepared =
                            model->beginEdit(expected, changes, {0, 0}, TextHistoryKind::PROGRAMMATIC, {}, stop);

                          if (!prepared) {
                            return std::make_shared<const Outcome>(std::unexpected(prepared.error()));
                          }

                          while (prepared->state() != EditableDocumentPreparationState::READY) {
                            auto progress = model->advanceEdit(*prepared, stop);

                            if (!progress) {
                              return std::make_shared<const Outcome>(std::unexpected(progress.error()));
                            }
                          }

                          return std::make_shared<const Outcome>(model->commitEdit(std::move(*prepared), stop));
                        });

                      if (!reply) {
                        co_return std::unexpected(reply.error());
                      }

                      *changed = (**reply).has_value();

                      co_return {};
                    }));

  terminal.drive = [&]() -> std::optional<std::string> {
    if (stage == 0 && bothReady(*state)) {
      stage = 1;

      return "\x1b[20~"; // F9 changes only model selection on the existing worker pool.
    }

    if (stage == 1 && *changed) {
      CHECK(state->observation->selection == EditableDocumentSelection{7, 0});
      stage = 2;
      actionEnd = std::chrono::steady_clock::now() + 100ms;

      return "\x1bOQ";
    }

    if (stage == 2 && !state->busy && std::chrono::steady_clock::now() >= actionEnd) {
      refused = !state->prepared && !state->failure.empty();
      done = true;

      return std::string{};
    }

    return {};
  };

  CHECK(scene.runApp(terminal) == 0);
  CHECK(terminal.closed);
  CHECK_FALSE(terminal.timedOut);
  CHECK(*changed);
  CHECK(done);
  CHECK(refused);
}

namespace {
/** @brief Private read-only recovery fixture; its own directory is removed after joined teardown. */
struct RecoveryFile {
  std::filesystem::path directory;
  std::filesystem::path path;

  explicit RecoveryFile(std::string_view text) {
    static std::atomic<std::uint64_t> sequence{};
    const auto identity = std::chrono::steady_clock::now().time_since_epoch().count();

    directory = std::filesystem::temp_directory_path() /
                ("portals-editable-recovery-" + std::to_string(identity) + "-" + std::to_string(++sequence));
    REQUIRE(std::filesystem::create_directory(directory));
    path = directory / "baseline.txt";

    std::ofstream file(path, std::ios::binary);

    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    file.close();
    REQUIRE(file.good());
  }

  ~RecoveryFile() {
    std::error_code ignored;

    std::filesystem::remove_all(directory, ignored);
  }
};

std::expected<EditableDocumentObservation, DocumentError>
observeJoined(const std::shared_ptr<EditableDocument> &model) {
  std::expected<EditableDocumentObservation, DocumentError> result =
    std::unexpected(DocumentError{SourceError::CALLBACK_FAILED, {}, {}});
  std::jthread worker([&] {
    result = model->observe();
  });

  worker.join();

  return result;
}

std::expected<std::string, DocumentError> readJoined(const std::shared_ptr<EditableDocument> &model) {
  std::expected<std::string, DocumentError> result =
    std::unexpected(DocumentError{SourceError::CALLBACK_FAILED, {}, {}});
  std::jthread worker([&] {
    auto observed = model->observe();

    if (!observed) {
      result = std::unexpected(observed.error());

      return;
    }

    std::array<std::byte, 4096> bytes{};
    auto read = model->read({observed->version.revision, 0}, bytes, {});

    if (!read) {
      result = std::unexpected(read.error());

      return;
    }

    result = std::string(reinterpret_cast<const char *>(bytes.data()), read->bytesRead);
  });

  worker.join();

  return result;
}
} // namespace

TEST_CASE("recovery admits the cold byte source before retiring accepted history under consumer backpressure") {
  RecoveryFile file(editableGuide::FIXTURE_TEXT);
  WorkbenchFixture fixture;
  auto state = fixture.state();
  FiniteTerminal terminal;
  std::optional<SourceCredit> held;
  int stage{};
  EditableDocumentVersion acceptedBefore;
  std::uint64_t contentBefore{};
  auto finishAt = std::chrono::steady_clock::now() + 8s;

  fixture.catalog->filePath = file.path;
  terminal.drive = [&]() -> std::optional<std::string> {
    if (stage == 0 && bothReady(*state)) {
      stage = 1;

      return "\x1bOQ";
    }

    if (stage == 1 && state->prepared && !state->busy) {
      stage = 2;

      return "\x1bOR";
    }

    if (stage == 2 && bothReady(*state) && state->observation->canUndo) {
      acceptedBefore = state->observation->version;
      contentBefore = state->observation->contentState;

      const auto usage = fixture.budget->usage();
      const auto capacity = fixture.budget->options().maxConsumers;

      REQUIRE(usage.consumers < capacity);
      held = take(fixture.budget->reserve({0, 0, 0, capacity - usage.consumers}));
      stage = 3;
      finishAt = std::chrono::steady_clock::now() + 150ms;

      return "\x1b[19~";
    }

    if (stage == 3 && !state->busy && std::chrono::steady_clock::now() >= finishAt) {
      return std::string{};
    }

    return {};
  };

  auto scene = editableGuide::makeWorkbench(fixture.session, fixture.source, state);

  CHECK(scene.runApp(terminal) == 0);
  CHECK(terminal.closed);
  CHECK_FALSE(terminal.timedOut);
  held.reset();

  CHECK(fixture.session->model == fixture.model);
  CHECK(fixture.session->generation == 1);

  const auto current = take(observeJoined(fixture.session->model));

  CHECK(current.version == acceptedBefore);
  CHECK(current.contentState == contentBefore);
  CHECK(current.dirty);
  CHECK(current.canUndo);
}

TEST_CASE("failed candidate observation preserves its matching recovery diagnostic after reconciliation") {
  RecoveryFile file(editableGuide::FIXTURE_TEXT);
  WorkbenchFixture fixture;
  auto state = fixture.state();
  FiniteTerminal terminal;
  int stage{};
  bool reasonVisible{};
  auto finishAt = std::chrono::steady_clock::now() + 8s;

  fixture.catalog->filePath = file.directory / "missing-baseline.txt";
  terminal.drive = [&]() -> std::optional<std::string> {
    if (stage == 0 && bothReady(*state)) {
      stage = 1;
      finishAt = std::chrono::steady_clock::now() + 150ms;

      return "\x1b[19~";
    }

    if (stage == 1 && bothReady(*state) && std::chrono::steady_clock::now() >= finishAt) {
      reasonVisible = state->failure.find("fixture could not be read") != std::string::npos;

      return std::string{};
    }

    return {};
  };

  auto scene = editableGuide::makeWorkbench(fixture.session, fixture.source, state);

  CHECK(scene.runApp(terminal) == 0);
  CHECK(terminal.closed);
  CHECK_FALSE(terminal.timedOut);
  CHECK(fixture.session->model == fixture.model);
  CHECK(state->generation == 1);
  CHECK(reasonVisible);
}

TEST_CASE("cold recovery refusal renders an idle status after releasing the shared busy lease") {
  WorkbenchFixture fixture;
  auto state = fixture.state();
  FiniteTerminal terminal;
  std::optional<SourceCredit> held;
  int stage{};
  bool idleVisible{};
  bool reasonVisible{};
  auto finishAt = std::chrono::steady_clock::now() + 8s;

  terminal.drive = [&]() -> std::optional<std::string> {
    if (stage == 0 && bothReady(*state)) {
      const auto usage = fixture.budget->usage();
      const auto capacity = fixture.budget->options().maxBytes;

      held = take(fixture.budget->reserve({capacity - usage.bytes, 0, 0, 0}));
      stage = 1;
      finishAt = std::chrono::steady_clock::now() + 100ms;

      return "\x1b[19~";
    }

    if (stage == 1 && !state->busy && std::chrono::steady_clock::now() >= finishAt) {
      const auto caption = take(state->status.text().get());

      idleVisible = caption.find(" | busy") == std::string::npos && caption.find(" | ready") != std::string::npos;
      reasonVisible = !state->failure.empty();

      return std::string{};
    }

    return {};
  };

  auto scene = editableGuide::makeWorkbench(fixture.session, fixture.source, state);

  CHECK(scene.runApp(terminal) == 0);
  held.reset();
  CHECK(terminal.closed);
  CHECK_FALSE(terminal.timedOut);
  CHECK_FALSE(state->busy);
  CHECK(idleVisible);
  CHECK(reasonVisible);
  CHECK(fixture.session->model == fixture.model);
}

TEST_CASE("recovery accepts changed or short baseline bytes without a phantom edit or Undo group") {
  std::string baseline;

  SUBCASE("changed prefix") {
    baseline = "Changed external baseline.\nThe file bytes must remain the accepted baseline.\n";
  }

  SUBCASE("short baseline") {
    baseline = "Hi";
  }

  SUBCASE("combining suffix") {
    baseline = "Replace\xCC\x81 external baseline.\nThe suffix extends the final demo grapheme.\n";
  }

  REQUIRE_FALSE(baseline.empty());

  RecoveryFile file(baseline);
  WorkbenchFixture fixture;
  auto state = fixture.state();
  FiniteTerminal terminal;
  int stage{};
  bool recovered{};
  auto finishAt = std::chrono::steady_clock::now() + 8s;

  fixture.catalog->filePath = file.path;
  terminal.drive = [&]() -> std::optional<std::string> {
    if (stage == 0 && bothReady(*state)) {
      stage = 1;
      finishAt = std::chrono::steady_clock::now() + 100ms;

      return "\x1b[19~";
    }

    if (stage == 1 && bothReady(*state) && std::chrono::steady_clock::now() >= finishAt) {
      recovered = state->generation > 2;

      return std::string{};
    }

    return {};
  };

  auto scene = editableGuide::makeWorkbench(fixture.session, fixture.source, state);

  CHECK(scene.runApp(terminal) == 0);
  CHECK(terminal.closed);
  CHECK_FALSE(terminal.timedOut);
  CHECK(recovered);
  CHECK(state->failure.empty());

  const auto current = take(observeJoined(fixture.session->model));

  CHECK_FALSE(current.dirty);
  CHECK_FALSE(current.canUndo);
  CHECK_FALSE(current.canRedo);
  CHECK(take(readJoined(fixture.session->model)) == baseline);
}

TEST_CASE("candidate initialization failure preserves the old accepted model and its history") {
  auto failRead = std::make_shared<std::atomic<bool>>(false);
  WorkbenchFixture fixture([failRead](std::stop_token) {
    if (failRead->load()) {
      throw std::runtime_error("controlled candidate initialization read failed");
    }
  });
  const auto oldCustom = fixture.session->sources[1];
  auto state = fixture.state();
  FiniteTerminal terminal;
  int stage{};
  EditableDocumentVersion acceptedBefore;
  std::uint64_t contentBefore{};
  auto finishAt = std::chrono::steady_clock::now() + 8s;

  terminal.drive = [&]() -> std::optional<std::string> {
    if (stage == 0 && bothReady(*state)) {
      stage = 1;

      return "\x1b[17~";
    }

    if (stage == 1 && state->source == 1 && bothReady(*state)) {
      stage = 2;

      return "\x1bOQ";
    }

    if (stage == 2 && state->prepared && !state->busy) {
      stage = 3;

      return "\x1bOR";
    }

    if (stage == 3 && bothReady(*state) && state->observation->canUndo) {
      acceptedBefore = state->observation->version;
      contentBefore = state->observation->contentState;
      *failRead = true;
      stage = 4;
      finishAt = std::chrono::steady_clock::now() + 150ms;

      return "\x1b[19~";
    }

    if (stage == 4 && !state->busy && std::chrono::steady_clock::now() >= finishAt) {
      *failRead = false;

      return std::string{};
    }

    return {};
  };

  auto scene = editableGuide::makeWorkbench(fixture.session, fixture.source, state);

  CHECK(scene.runApp(terminal) == 0);
  CHECK(terminal.closed);
  CHECK_FALSE(terminal.timedOut);
  CHECK(fixture.session->model == oldCustom);
  CHECK(fixture.session->generation == 2);

  const auto current = take(observeJoined(fixture.session->model));

  CHECK(current.version == acceptedBefore);
  CHECK(current.contentState == contentBefore);
  CHECK(current.dirty);
  CHECK(current.canUndo);
}

namespace {
/** @brief Cooperative test backend whose transient metadata failure precedes edit admission. */
class FailingMetadataProvider final : public ByteDocumentProvider {
public:
  FailingMetadataProvider(std::shared_ptr<ByteDocumentProvider> baseline, std::shared_ptr<std::atomic<bool>> failing)
      : baseline_(std::move(baseline)), failing_(std::move(failing)) {
  }

  ByteDocumentCapabilities capabilities() const noexcept override {
    return baseline_->capabilities();
  }

  std::expected<ByteDocumentMetadata, DocumentError> metadata(std::stop_token stop) override {
    if (failing_->load()) {
      return std::unexpected(DocumentError{SourceError::IO_ERROR, {}, {}});
    }

    return baseline_->metadata(stop);
  }

  std::expected<ByteReadResult, DocumentError> read(const ByteReadCommand &command, std::span<std::byte> destination,
                                                    std::stop_token stop) override {
    return baseline_->read(command, destination, stop);
  }

private:
  std::shared_ptr<ByteDocumentProvider> baseline_;
  std::shared_ptr<std::atomic<bool>> failing_;
};
} // namespace

TEST_CASE("a new failed Prepare retires old staging without changing accepted history or allowing stale Commit") {
  auto failMetadata = std::make_shared<std::atomic<bool>>(false);
  WorkbenchFixture fixture;
  auto provider = std::make_shared<FailingMetadataProvider>(fixture.provider, failMetadata);

  fixture.model = take(EditableDocument::create(provider, fixture.budget));
  fixture.session->model = fixture.model;
  fixture.session->sources[0] = fixture.model;
  fixture.source = ui::document(fixture.model, fixture.budget);
  fixture.catalog->bindings[0].descriptor = fixture.source;

  auto state = fixture.state();
  FiniteTerminal terminal;
  int stage{};
  EditableDocumentVersion acceptedBefore;
  std::uint64_t contentBefore{};
  bool retired{};
  bool commitRefused{};
  auto finishAt = std::chrono::steady_clock::now() + 8s;

  terminal.drive = [&]() -> std::optional<std::string> {
    if (stage == 0 && bothReady(*state)) {
      stage = 1;

      return "\x1bOQ";
    }

    if (stage == 1 && state->prepared && !state->busy) {
      stage = 2;

      return "\x1bOR";
    }

    if (stage == 2 && bothReady(*state) && state->observation->canUndo) {
      acceptedBefore = state->observation->version;
      contentBefore = state->observation->contentState;
      take(state->replacement.text().set("stale second draft").result());
      stage = 3;

      return "\x1bOQ";
    }

    if (stage == 3 && state->prepared && !state->busy) {
      take(state->replacement.text().set("new rejected draft").result());
      *failMetadata = true;
      stage = 4;
      finishAt = std::chrono::steady_clock::now() + 150ms;

      return "\x1bOQ";
    }

    if (stage == 4 && !state->busy && std::chrono::steady_clock::now() >= finishAt) {
      retired = !state->prepared;
      *failMetadata = false;
      stage = 5;

      return "\x1b[15~"; // F5 re-observes the recovered provider before another mutation.
    }

    if (stage == 5 && bothReady(*state)) {
      stage = 6;
      finishAt = std::chrono::steady_clock::now() + 150ms;

      return "\x1bOR";
    }

    if (stage == 6 && !state->busy && std::chrono::steady_clock::now() >= finishAt) {
      commitRefused = state->failure.find("Prepare a complete edit") != std::string::npos;

      return std::string{};
    }

    return {};
  };

  auto scene = editableGuide::makeWorkbench(fixture.session, fixture.source, state);

  CHECK(scene.runApp(terminal) == 0);
  CHECK(terminal.closed);
  CHECK_FALSE(terminal.timedOut);
  CHECK(retired);
  INFO("final failure: ", state->failure);
  INFO("needsReconcile: ", state->needsReconcile);
  INFO("displayed generation: ", state->generation);
  CHECK(commitRefused);

  const auto current = take(observeJoined(fixture.session->model));

  CHECK(current.version == acceptedBefore);
  CHECK(current.contentState == contentBefore);
  CHECK(current.dirty);
  CHECK(current.canUndo);
}