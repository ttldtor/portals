// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "../src/widgets/windowed_line_edit_state.hpp"
#include <doctest.h>
#include <portals/render.hpp>
#include <portals/ui.hpp>

#include <atomic>
#include <future>
#include <source_location>
#include <stdexcept>
#include <thread>

namespace {
using namespace portals;

template <class T, class E>
T take(std::expected<T, E> value, std::source_location origin = std::source_location::current()) {
  INFO("checked call line=", origin.line());

  if constexpr (std::same_as<E, TreeError>) {
    if (!value) {
      INFO("tree error=", static_cast<int>(value.error()));
      REQUIRE(value.has_value());
    }
  }
  if constexpr (std::same_as<E, ManagedError>) {
    if (!value) {
      INFO("phase=", static_cast<int>(value.error().phase));
      REQUIRE(value.has_value());
    }
  }

  REQUIRE(value.has_value());

  if constexpr (!std::is_void_v<T>) {
    return std::move(*value);
  }
}

class Executor final : public BackgroundExecutor {
public:
  std::shared_ptr<BackgroundJob> job;
  std::uint64_t epoch{};
  bool immediate{};
  bool cancelNext{};
  bool publishResults{true};
  std::optional<BackgroundError> reject;
  std::size_t submitCalls{};

  std::expected<BackgroundTicket, BackgroundError> submit(std::unique_ptr<BackgroundJob> &input) override {
    ++submitCalls;

    if (reject) {
      return std::unexpected(*reject);
    }

    if (job) {
      return std::unexpected(BackgroundError::WOULD_BLOCK);
    }

    job = std::move(input);
    const auto accepted = job;

    if (immediate) {
      runOne();
    }

    return BackgroundTicket(accepted);
  }

  void service() noexcept override {
  }

  std::uint64_t capacityEpoch() const noexcept override {
    return epoch;
  }

  void runOne() {
    auto owned = std::exchange(job, {});

    if (!owned) {
      return;
    }

    const auto cancelled = std::exchange(cancelNext, false);
    std::thread worker([&] {
      if (cancelled) {
        owned->requestStop();
      }

      owned->run(owned->stopToken());

      if (publishResults) {
        CHECK(owned->publish().has_value());
      }
    });

    worker.join();
    ++epoch;
  }
};

class Provider final : public ByteDocumentProvider {
public:
  std::thread::id ui = std::this_thread::get_id();
  std::string bytes;
  std::optional<std::uint64_t> virtualExtent;
  bool virtualBytes{};
  std::size_t shortRead{std::numeric_limits<std::size_t>::max()};
  std::atomic<std::size_t> reads{};
  std::atomic<std::size_t> readBytes{};
  std::atomic<std::uint64_t> lastReadOffset{std::numeric_limits<std::uint64_t>::max()};
  std::atomic<std::size_t> metadataCalls{};
  std::atomic<bool> uiOperation{};

  ByteDocumentCapabilities capabilities() const noexcept override {
    return {true, true, false};
  }

  std::expected<ByteDocumentMetadata, DocumentError> metadata(std::stop_token) override {
    uiOperation = uiOperation || std::this_thread::get_id() == ui;
    ++metadataCalls;

    return ByteDocumentMetadata{1, virtualBytes ? virtualExtent : std::optional<std::uint64_t>{bytes.size()}};
  }

  std::expected<ByteReadResult, DocumentError> read(const ByteReadCommand &command, std::span<std::byte> destination,
                                                    std::stop_token) override {
    uiOperation = uiOperation || std::this_thread::get_id() == ui;
    ++reads;
    lastReadOffset = command.offset;
    const auto extent = virtualBytes ? virtualExtent : std::optional<std::uint64_t>{bytes.size()};

    if (extent && command.offset > *extent) {
      return std::unexpected(DocumentError{SourceError::INVALID_ARGUMENT, {}, {}});
    }

    const auto amount = std::min(destination.size(), shortRead);
    const auto count =
      extent ? static_cast<std::size_t>(std::min<std::uint64_t>(amount, *extent - command.offset)) : amount;

    for (std::size_t i = 0; i < count; ++i) {
      destination[i] =
        virtualBytes ? std::byte{'x'} : static_cast<std::byte>(bytes[static_cast<std::size_t>(command.offset) + i]);
    }

    readBytes += count;

    return ByteReadResult{count, extent && command.offset + count == *extent};
  }
};

std::shared_ptr<EditableDocument> document(std::shared_ptr<Provider> provider, std::shared_ptr<SourceBudget> budget,
                                           std::size_t readBytes = 64 * 1024) {
  return take(EditableDocument::create(std::move(provider), std::move(budget), {readBytes}));
}

std::string readAll(const std::shared_ptr<EditableDocument> &model) {
  return std::async(std::launch::async,
                    [model] {
                      const auto current = take(model->observe());

                      REQUIRE(current.byteExtent.has_value());
                      REQUIRE(*current.byteExtent < 4096);

                      std::string text(static_cast<std::size_t>(*current.byteExtent), '\0');
                      std::size_t done{};

                      while (done < text.size()) {
                        const auto read = take(model->read({current.version.revision, done},
                                                           std::as_writable_bytes(std::span(text)).subspan(done), {}));

                        REQUIRE(read.bytesRead > 0);
                        done += read.bytesRead;
                      }

                      return text;
                    })
    .get();
}

EditableDocumentReceipt externalChange(const std::shared_ptr<EditableDocument> &model,
                                       std::optional<EditableTextReplacement> change,
                                       EditableDocumentSelection selection) {
  return std::async(std::launch::async,
                    [model, change, selection] {
                      const auto before = take(model->observe());
                      const auto changes = change ? std::span(&*change, 1) : std::span<const EditableTextReplacement>{};
                      auto prepared = take(
                        model->beginEdit(before.version, changes, selection, TextHistoryKind::PROGRAMMATIC, {7, 1024}));

                      for (std::size_t step = 0; step < 4096; ++step) {
                        const auto advanced = take(model->advanceEdit(prepared));

                        if (advanced.state == EditableDocumentPreparationState::READY) {
                          return take(model->commitEdit(std::move(prepared)));
                        }
                      }

                      FAIL("Foreign model transaction exceeded its bounded test watchdog");

                      return EditableDocumentReceipt{};
                    })
    .get();
}

struct Fixture {
  Executor executor;
  std::shared_ptr<SourceBudget> budget = take(SourceBudget::create());
  std::shared_ptr<Provider> provider = std::make_shared<Provider>();
  std::shared_ptr<EditableDocument> model;
  std::unique_ptr<Application> app = take(Application::create({.backgroundExecutor = &executor}));
  std::unique_ptr<ManagedScene> scene = take(ManagedScene::create(*app));
  ui::Ref<WindowedLineEdit> input;
  Node<WindowedLineEdit> node;
  CellSize size{32, 4};

  explicit Fixture(std::string text, ui::WindowedLineEditConfig config = {},
                   std::function<void(Provider &)> customize = {}, std::size_t modelReadBytes = 64 * 1024,
                   std::optional<ui::Ref<WindowedLineEdit>> second = {}) {
    provider->bytes = std::move(text);

    if (customize) {
      customize(*provider);
    }

    model = document(provider, budget, modelReadBytes);
    if (second) {
      take(ui::mount(*scene, ui::column(ui::windowedLineEdit(input, model, std::move(config)),
                                        ui::windowedLineEdit(*second, model))));
      node = input.node();
    } else {
      node = take(ui::mount(*scene, ui::windowedLineEdit(input, model, std::move(config))));
    }

    take(scene->focus(node));
  }

  ~Fixture() {
    scene.reset();
    executor.runOne();
    app.reset();
  }

  void pump() {
    take(app->scheduler().dispatch());
    take(scene->afterDispatch(*app));
    take(scene->prepare(*app, size));
    const auto bounds = take(CellRect::from({}, size));
    std::optional<LayoutSnapshot> layout;

    take(app->tree().frame([&] {
      take(layoutTree(app->tree(), app->root(), bounds, bounds));
      layout.emplace(take(LayoutSnapshot::capture(app->tree(), app->root(), LayoutSnapshotProfile::GEOMETRY)));
    }));
    take(scene->prepareViews(*app, *layout));
    take(scene->completedLayout(*app));
  }

  void settle(std::string_view stage = {}, std::size_t maxTurns = 512, bool traceCompletion = false) {
    const auto readsBefore = provider->reads.load();
    const auto bytesBefore = provider->readBytes.load();

    for (std::size_t turn = 0; turn < maxTurns; ++turn) {
      pump();
      executor.runOne();
      pump();

      const auto state = input.status();

      if (!state) {
        return;
      }

      if (!state->pendingCommands && !executor.job) {
        if (traceCompletion) {
          MESSAGE("settle diagnostic completion stage=", stage, " turns=", turn + 1,
                  " source read delta=", provider->reads.load() - readsBefore,
                  " source byte delta=", provider->readBytes.load() - bytesBefore);
        }

        return;
      }
    }

    const auto stalled = input.status();

    INFO("settle stage=", stage, " finite bound=", maxTurns);
    INFO("status available=", stalled.has_value());
    INFO("pending=", stalled ? stalled->pendingCommands : 0, " preparing=", stalled ? stalled->preparing : false);
    INFO("selection cursor=", stalled ? stalled->selection.cursor : 0,
         " anchor=", stalled ? stalled->selection.anchor : 0);
    INFO("selection revision=", stalled ? stalled->version.revision : 0,
         " lineage=", stalled ? stalled->version.resource.lineage : 0);
    INFO("provider reads=", provider->reads.load(), " read bytes=", provider->readBytes.load(),
         " last offset=", provider->lastReadOffset.load());
    INFO("executor job=", static_cast<bool>(executor.job), " submit calls=", executor.submitCalls);
    FAIL("Editor work did not settle within the deterministic fixture watchdog");
  }

  void event(const InputEvent &inputEvent) {
    if (!take(scene->input(*app, inputEvent))) {
      CHECK(take(app->router().dispatch(inputEvent)).status == DispatchStatus::HANDLED);
    }
  }

  void text(char32_t cp) {
    event(TextInputEvent{cp, {}});
  }

  void key(InputKey key, InputModifiers modifiers = {}) {
    event(KeyEvent{key, {}, modifiers, KeyAction::PRESS});
  }
};
} // namespace

TEST_CASE("windowed editor owns input and preserves typing navigation typing order") {
  Fixture fixture("tail");

  CHECK(fixture.provider->metadataCalls == 0);
  fixture.settle();
  fixture.text(U'A');
  fixture.key(InputKey::LEFT);
  fixture.text(U'B');
  CHECK(take(fixture.input.status()).pendingCommands == 3);
  fixture.settle();

  CHECK(readAll(fixture.model) == "BAtail");
  CHECK(take(fixture.input.status()).selection == EditableDocumentSelection{1, 1});
  CHECK_FALSE(fixture.provider->uiOperation.load());
  take(fixture.input.undo());
  fixture.settle();
  CHECK(readAll(fixture.model) == "Atail");
  CHECK(take(fixture.input.status()).selection == EditableDocumentSelection{0, 0});
  take(fixture.input.redo());
  fixture.settle();
  CHECK(readAll(fixture.model) == "BAtail");
}

TEST_CASE("windowed editor refuses a busy switch and restores independent model selection") {
  Fixture fixture("abcdef");
  fixture.settle();
  auto secondProvider = std::make_shared<Provider>();

  secondProvider->bytes = "second";
  const auto second = document(secondProvider, fixture.budget);
  const auto initial = take(fixture.input.status());

  take(fixture.input.setSelection(initial.version, {5, 3}));
  CHECK_FALSE(fixture.input.setModel(second));
  fixture.settle();
  take(fixture.input.setModel(second));
  fixture.settle();
  CHECK(take(fixture.input.status()).selection == EditableDocumentSelection{0, 0});
  take(fixture.input.setModel(fixture.model));
  fixture.settle();
  CHECK(take(fixture.input.status()).selection == EditableDocumentSelection{5, 3});
}

TEST_CASE("windowed editor queue refusal never drops already admitted characters") {
  ui::WindowedLineEditConfig config;

  config.options.maxPendingCommands = 2;
  config.options.maxPendingBytes = 2;
  Fixture fixture("", config);

  fixture.settle();
  fixture.text(U'A');
  fixture.text(U'B');
  fixture.text(U'C');
  const auto pending = take(fixture.input.status());

  CHECK(pending.pendingCommands == 2);
  REQUIRE(pending.result.has_value());
  REQUIRE(pending.result->error.has_value());
  CHECK(pending.result->error->tree == TreeError::WOULD_BLOCK);
  CHECK(pending.result->command == WindowedLineEditCommand::INSERT);
  fixture.settle();
  CHECK(readAll(fixture.model) == "AB");
}

TEST_CASE("windowed editor navigates complete graphemes through one-byte provider reads") {
  ui::WindowedLineEditConfig config;

  config.options.maxWindowBytes = 256;
  config.options.proof.maxStepBytes = 1;
  Fixture fixture("e\xcc\x81Z", config, [](Provider &provider) {
    provider.shortRead = 1;
  });

  fixture.settle();
  fixture.key(InputKey::RIGHT);
  fixture.settle();
  CHECK(take(fixture.input.status()).selection.cursor == 3);
  fixture.key(InputKey::BACKSPACE);
  fixture.settle();
  CHECK(readAll(fixture.model) == "Z");
  take(fixture.input.undo());
  fixture.settle();
  CHECK(readAll(fixture.model) == "e\xcc\x81Z");
  CHECK(take(fixture.input.status()).selection.cursor == 3);
}

TEST_CASE("windowed editor End and Select All retain bounded windows above four GiB") {
  constexpr auto EXTENT = std::uint64_t{1} << 33;
  constexpr std::size_t MODEL_READ_BYTES = 7;
  ui::WindowedLineEditConfig config;

  config.options.maxWindowBytes = 256;
  Fixture fixture(
    "", config,
    [EXTENT](Provider &provider) {
      provider.virtualBytes = true;
      provider.virtualExtent = EXTENT;
    },
    MODEL_READ_BYTES);

  fixture.settle();
  fixture.key(InputKey::END);
  fixture.settle();
  CHECK(take(fixture.input.status()).selection.cursor == EXTENT);
  fixture.event(KeyEvent{InputKey::CHARACTER, U'a', {.control = true}, KeyAction::PRESS});
  fixture.settle();
  const auto selected = take(fixture.input.status());

  CHECK(selected.selection == EditableDocumentSelection{EXTENT, 0});
  CHECK(selected.visibleLast - selected.visibleFirst <= config.options.maxWindowBytes);
  CHECK(fixture.provider->readBytes < 32768);
  CHECK(fixture.budget->usage().bytes < 1024 * 1024);
  CHECK_FALSE(fixture.provider->uiOperation.load());
}

TEST_CASE("windowed editor terminal callback may remove its own node after an accepted write") {
  Fixture *owner{};
  bool removed{};
  ui::WindowedLineEditConfig config;

  config.result = [&](const WindowedLineEditResult &result) -> std::expected<void, TreeError> {
    if (result.receipt && owner) {
      take(owner->scene->remove(owner->node));
      removed = true;
    }

    return {};
  };
  Fixture fixture("tail", config);

  owner = &fixture;
  fixture.settle();
  fixture.text(U'A');
  fixture.settle();
  CHECK(removed);
  CHECK(readAll(fixture.model) == "Atail");
  CHECK_FALSE(fixture.input.status());
}

TEST_CASE("windowed editor callback failure does not reuse an old completion for later input") {
  bool thrown{};
  std::optional<EditableDocumentReceipt> accepted;
  std::uint64_t acceptedSequence{};
  ui::WindowedLineEditConfig config;

  config.result = [&](const WindowedLineEditResult &result) -> std::expected<void, TreeError> {
    if (result.receipt && !thrown) {
      thrown = true;
      accepted = result.receipt;
      acceptedSequence = result.sequence;

      throw std::runtime_error("observer failed after acceptance");
    }

    return {};
  };
  Fixture fixture("", config);

  fixture.settle();
  fixture.text(U'A');
  fixture.settle();
  CHECK(thrown);
  CHECK(readAll(fixture.model) == "A");
  const auto afterObserver = take(fixture.input.status());

  REQUIRE(accepted.has_value());
  REQUIRE(afterObserver.result.has_value());
  CHECK(afterObserver.result->sequence == acceptedSequence);
  REQUIRE(afterObserver.result->receipt.has_value());
  CHECK(afterObserver.result->receipt->version == accepted->version);
  CHECK(afterObserver.result->receipt->selection == accepted->selection);
  fixture.text(U'B');
  fixture.settle();
  CHECK(readAll(fixture.model) == "AB");
  CHECK(take(fixture.input.status()).pendingCommands == 0);
}

TEST_CASE("windowed editor throwing clipboard refuses Cut without blocking the command head") {
  class ThrowingClipboard final : public Clipboard {
  public:
    std::expected<std::string, TreeError> read(std::size_t) override {
      return std::string{};
    }

    std::expected<void, TreeError> write(std::string_view) override {
      throw std::runtime_error("clipboard service failed");
    }
  };

  ui::WindowedLineEditConfig config;

  config.clipboard = std::make_shared<ThrowingClipboard>();
  Fixture fixture("abc", config);

  fixture.settle();
  const auto initial = take(fixture.input.status());

  take(fixture.input.setSelection(initial.version, {0, 2}));
  fixture.settle();
  fixture.event(KeyEvent{InputKey::CHARACTER, U'x', {.control = true}, KeyAction::PRESS});
  fixture.settle();
  const auto result = take(fixture.input.status());

  CHECK(readAll(fixture.model) == "abc");
  CHECK(result.pendingCommands == 0);
  REQUIRE(result.result.has_value());
  REQUIRE(result.result->error.has_value());
  CHECK(result.result->error->tree == TreeError::CALLBACK_FAILED);
}

TEST_CASE("windowed editor clipboard read cannot retarget paste after a reentrant model switch") {
  class RebindingClipboard final : public Clipboard {
  public:
    std::function<void()> rebind;

    std::expected<std::string, TreeError> read(std::size_t) override {
      rebind();

      return std::string("X");
    }

    std::expected<void, TreeError> write(std::string_view) override {
      return {};
    }
  };

  auto clipboard = std::make_shared<RebindingClipboard>();
  ui::WindowedLineEditConfig config;

  config.clipboard = clipboard;
  Fixture fixture("first", config);

  fixture.settle();
  auto secondProvider = std::make_shared<Provider>();

  secondProvider->bytes = "second";
  const auto second = document(secondProvider, fixture.budget);

  clipboard->rebind = [&] {
    take(fixture.input.setModel(second));
  };
  fixture.event(KeyEvent{InputKey::CHARACTER, U'v', {.control = true}, KeyAction::PRESS});
  fixture.settle();

  CHECK(readAll(fixture.model) == "first");
  CHECK(readAll(second) == "second");
  const auto observation = std::async(std::launch::async, [&] {
                             return take(second->observe());
                           }).get();

  CHECK(take(fixture.input.status()).version == observation.version);
}

TEST_CASE("windowed editor checked mutations refuse a tree frame without changing the model") {
  Fixture fixture("first");

  fixture.settle();
  auto secondProvider = std::make_shared<Provider>();

  secondProvider->bytes = "second";
  const auto second = document(secondProvider, fixture.budget);
  const auto before = take(fixture.input.status());
  std::expected<void, ManagedError> replaced;
  std::expected<void, ManagedError> selected;

  take(fixture.app->tree().frame([&] {
    replaced = fixture.input.setModel(second);
    selected = fixture.input.setSelection(before.version, {2, 2});
  }));

  REQUIRE_FALSE(replaced.has_value());
  REQUIRE_FALSE(selected.has_value());
  CHECK(std::get<TreeError>(replaced.error().cause) == TreeError::WOULD_BLOCK);
  CHECK(std::get<TreeError>(selected.error().cause) == TreeError::WOULD_BLOCK);
  CHECK(take(fixture.input.status()).version == before.version);
  CHECK(take(fixture.input.status()).selection == before.selection);
}

TEST_CASE("windowed editor choosing its current idle model preserves its reading position") {
  Fixture fixture("abcdef");

  fixture.settle();
  const auto initial = take(fixture.input.status());

  take(fixture.input.setSelection(initial.version, {5, 3}));
  fixture.settle();
  take(fixture.input.setModel(fixture.model));
  fixture.settle();
  CHECK(take(fixture.input.status()).selection == EditableDocumentSelection{5, 3});
}

TEST_CASE("windowed editor retries unchanged-byte selection staleness at its original target") {
  Fixture fixture("tail");

  fixture.settle();
  fixture.text(U'A');
  fixture.pump();
  fixture.executor.runOne();
  const auto foreign = externalChange(fixture.model, {}, {2, 2});

  CHECK_FALSE(foreign.changed);
  fixture.settle();
  CHECK(readAll(fixture.model) == "Atail");
  const auto state = take(fixture.input.status());

  REQUIRE(state.result.has_value());
  REQUIRE(state.result->receipt.has_value());
  CHECK_FALSE(state.result->error.has_value());
  take(fixture.input.undo());
  fixture.settle();
  CHECK(take(fixture.input.status()).selection == EditableDocumentSelection{0, 0});
}

TEST_CASE("windowed editor exhausted selection retry and foreign byte edits never retarget dependent input") {
  for (const bool bytesChanged : {false, true}) {
    ui::WindowedLineEditConfig config;

    config.options.maxPreparationRetries = 0;
    Fixture fixture("tail", config);

    fixture.settle();
    fixture.text(U'A');
    fixture.key(InputKey::LEFT);
    fixture.text(U'B');
    fixture.pump();
    fixture.executor.runOne();
    externalChange(fixture.model, bytesChanged ? std::optional{EditableTextReplacement{0, 0, "F"}} : std::nullopt,
                   {2, 2});
    fixture.settle();

    CHECK(readAll(fixture.model) == (bytesChanged ? "Ftail" : "tail"));
    const auto state = take(fixture.input.status());

    CHECK(state.pendingCommands == 0);
    REQUIRE(state.result.has_value());
    REQUIRE(state.result->error.has_value());
    REQUIRE(state.result->error->document.has_value());
    CHECK(state.result->error->document->code == TextDocumentError::STALE);

    if (bytesChanged) {
      fixture.text(U'C');
      fixture.settle();
      const auto fresh = take(fixture.input.status());

      REQUIRE(fresh.result.has_value());
      CHECK_FALSE(fresh.result->receipt.has_value());
      REQUIRE(fresh.result->error.has_value());
      REQUIRE(fresh.result->error->document.has_value());
      CHECK(fresh.result->error->document->code == TextDocumentError::STALE);
      CHECK(readAll(fixture.model) == "Ftail");
    }
  }
}

TEST_CASE("windowed editor cancellation after commit retains the accepted receipt without replay") {
  Fixture fixture("tail");

  fixture.settle();
  const auto initial = take(fixture.input.status()).version;

  fixture.text(U'A');
  bool accepted{};

  for (std::size_t step = 0; step < 128; ++step) {
    fixture.pump();
    fixture.executor.runOne();
    const auto current = std::async(std::launch::async, [&] {
                           return take(fixture.model->observe());
                         }).get();

    if (current.version != initial) {
      accepted = true;

      break;
    }
  }

  REQUIRE(accepted);
  fixture.executor.cancelNext = true;
  fixture.settle();
  const auto state = take(fixture.input.status());

  REQUIRE(state.result.has_value());
  REQUIRE(state.result->receipt.has_value());
  CHECK(state.result->outcome == WindowedLineEditOutcome::APPLIED);
  CHECK(state.result->receipt->version.revision == initial.revision + 1);
  CHECK(readAll(fixture.model) == "Atail");
  fixture.settle();
  CHECK(readAll(fixture.model) == "Atail");
}

TEST_CASE("windowed editor retains accepted input when its readiness notification is suppressed") {
  Fixture fixture("tail");

  fixture.settle();
  const auto initial = take(fixture.input.status()).version;

  fixture.executor.publishResults = false;
  fixture.text(U'A');
  fixture.settle();
  const auto state = take(fixture.input.status());

  REQUIRE(state.result.has_value());
  REQUIRE(state.result->receipt.has_value());
  CHECK(state.result->receipt->version.revision == initial.revision + 1);
  CHECK(readAll(fixture.model) == "Atail");
  fixture.settle();
  CHECK(readAll(fixture.model) == "Atail");
}

TEST_CASE("windowed editor removal after acceptance closes later queued input before provider work") {
  Fixture *owner{};
  std::size_t metadataAtRemoval{};
  bool removed{};
  ui::WindowedLineEditConfig config;

  config.result = [&](const WindowedLineEditResult &result) -> std::expected<void, TreeError> {
    if (result.receipt && owner && !removed) {
      owner->executor.immediate = true;
      metadataAtRemoval = owner->provider->metadataCalls.load();
      take(owner->scene->remove(owner->node));
      removed = true;
    }

    return {};
  };
  Fixture fixture("tail", config);

  owner = &fixture;
  fixture.settle();
  fixture.text(U'A');
  fixture.text(U'B');
  fixture.text(U'C');
  fixture.settle();

  REQUIRE(removed);
  CHECK(fixture.provider->metadataCalls == metadataAtRemoval);
  CHECK(readAll(fixture.model) == "Atail");
}

TEST_CASE("windowed editor restores a model-qualified viewport containing wide glyphs") {
  class Sink final : public PaintContext {
  public:
    std::expected<void, TreeError> submit(std::span<const RenderCommand>) override {
      return {};
    }
  };

  std::string source;

  for (std::size_t count = 0; count < 100; ++count) {
    source += "\xe7\x95\x8c"
              "x";
  }

  ui::WindowedLineEditConfig config;

  config.options.maxWindowBytes = 256;
  Fixture fixture(std::move(source), config);

  fixture.size = {12, 4};
  fixture.settle();
  const auto version = take(fixture.input.status()).version;

  take(fixture.input.setSelection(version, {340, 340}));
  fixture.settle();
  const auto visible = [&] {
    Sink sink;

    take(fixture.app->tree().frame([&] {
      take(fixture.app->tree().paint(fixture.node, sink));
    }));
    std::pair<std::uint64_t, std::int32_t> result;

    take(fixture.app->tree().read(fixture.node, [&](const WindowedLineEdit &widget) {
      const auto state = detail::WindowedLineEditAccess::shared(widget);

      REQUIRE(state->frame);
      REQUIRE(state->frame->text);
      std::int32_t column{};

      for (const auto &cluster : state->frame->text->graphemes()) {
        if (column + cluster.cells > state->scroll) {
          result = {state->frame->first + cluster.byte_begin, state->scroll - column};

          return;
        }

        column += cluster.cells;
      }

      result = {state->frame->last, 0};
    }));

    return result;
  };
  const auto before = visible();
  auto other = std::make_shared<Provider>();

  other->bytes = "other";
  take(fixture.input.setModel(document(other, fixture.budget)));
  fixture.settle();
  take(fixture.input.setModel(fixture.model));
  fixture.settle();

  CHECK(visible() == before);
  CHECK(take(fixture.input.status()).selection == EditableDocumentSelection{340, 340});
}

TEST_CASE("windowed editor explicit refresh updates a second view without synchronizing its cursor") {
  ui::Ref<WindowedLineEdit> other;
  ui::WindowedLineEditConfig config;

  config.result = [other](const WindowedLineEditResult &result) -> std::expected<void, TreeError> {
    if (result.receipt && result.receipt->changed) {
      CHECK(other.refresh().has_value());
    }

    return {};
  };
  Fixture fixture("abcdef", config, {}, EditableDocumentOptions{}.maxReadBytes, other);
  const auto second = other.node();

  fixture.settle();
  const auto before = take(other.status());

  take(other.setSelection(before.version, {5, 3}));
  fixture.settle();
  fixture.text(U'X');
  fixture.settle();

  CHECK(readAll(fixture.model) == "Xabcdef");
  CHECK(take(fixture.input.status()).selection == EditableDocumentSelection{1, 1});
  CHECK(take(other.status()).selection == EditableDocumentSelection{6, 4});
  CHECK(take(other.status()).version == take(fixture.input.status()).version);
  CHECK(take(other.status()).pendingCommands == 0);
  CHECK(second.id() != fixture.node.id());
}

TEST_CASE("windowed editor paste is a separate model history operation") {
  Fixture fixture("");

  fixture.settle();
  fixture.text(U'A');
  fixture.settle();
  fixture.event(PasteInputEvent{"BC"});
  fixture.settle();
  CHECK(readAll(fixture.model) == "ABC");
  take(fixture.input.undo());
  fixture.settle();
  CHECK(readAll(fixture.model) == "A");
  take(fixture.input.redo());
  fixture.settle();
  CHECK(readAll(fixture.model) == "ABC");
}

TEST_CASE("windowed editor observer rebind then throw cannot put the old receipt in the new binding") {
  Fixture *owner{};
  std::shared_ptr<EditableDocument> other;
  std::optional<EditableDocumentReceipt> accepted;
  bool rebound{};
  ui::WindowedLineEditConfig config;

  config.result = [&](const WindowedLineEditResult &result) -> std::expected<void, TreeError> {
    if (result.receipt && !rebound) {
      accepted = result.receipt;
      take(owner->input.setModel(other));
      rebound = true;

      throw std::runtime_error("old observer failed after rebinding");
    }

    return {};
  };
  Fixture fixture("tail", config);

  owner = &fixture;
  fixture.settle();
  auto secondProvider = std::make_shared<Provider>();

  secondProvider->bytes = "other";
  other = document(secondProvider, fixture.budget);
  fixture.text(U'A');

  for (std::size_t step = 0; step < 128 && !rebound; ++step) {
    fixture.pump();

    if (!rebound) {
      fixture.executor.runOne();
    }
  }

  REQUIRE(rebound);
  REQUIRE(accepted.has_value());
  const auto intermediate = take(fixture.input.status());

  if (intermediate.result) {
    CHECK_FALSE(intermediate.result->receipt.has_value());
  }
  CHECK(readAll(fixture.model) == "Atail");
  fixture.settle();
  CHECK(readAll(other) == "other");
  const auto observed = std::async(std::launch::async, [&] {
                          return take(other->observe());
                        }).get();

  CHECK(take(fixture.input.status()).version == observed.version);
}

TEST_CASE("windowed editor capacity waiting never reports a pending command as refused") {
  std::vector<WindowedLineEditResult> outcomes;
  ui::WindowedLineEditConfig config;

  config.result = [&](const WindowedLineEditResult &result) -> std::expected<void, TreeError> {
    outcomes.push_back(result);

    return {};
  };
  Fixture fixture("tail", config);

  fixture.settle();
  outcomes.clear();
  const auto available = fixture.budget->options().maxWork - fixture.budget->usage().work;
  auto held = take(fixture.budget->reserve({0, 0, available, 0}));

  fixture.text(U'A');
  fixture.pump();
  fixture.pump();

  CHECK(take(fixture.input.status()).pendingCommands == 1);
  CHECK(outcomes.empty());
  held = {};
  fixture.settle();

  CHECK(readAll(fixture.model) == "Atail");
  REQUIRE(outcomes.size() == 1);
  REQUIRE(outcomes.front().receipt.has_value());
  CHECK(outcomes.front().outcome == WindowedLineEditOutcome::APPLIED);
}

TEST_CASE("windowed editor executor backpressure waits for a new capacity epoch") {
  Fixture fixture("tail");

  fixture.settle();
  fixture.executor.reject = BackgroundError::WOULD_BLOCK;
  const auto before = fixture.executor.submitCalls;

  fixture.text(U'A');
  fixture.pump();
  fixture.pump();
  fixture.pump();
  CHECK(take(fixture.input.status()).pendingCommands == 1);
  CHECK(fixture.executor.submitCalls == before + 1);
  fixture.executor.reject.reset();
  ++fixture.executor.epoch;
  fixture.settle();

  CHECK(readAll(fixture.model) == "Atail");
  CHECK(take(fixture.input.status()).pendingCommands == 0);
}

TEST_CASE("windowed editor permanent executor refusal completes its exact head and preserves accepted receipts") {
  for (const auto failure : {BackgroundError::NO_MEMORY, BackgroundError::CLOSED}) {
    for (const bool afterAcceptance : {false, true}) {
      Fixture fixture("tail");

      fixture.settle();
      const auto initial = take(fixture.input.status()).version;

      fixture.text(U'A');

      if (afterAcceptance) {
        bool accepted{};

        for (std::size_t step = 0; step < 128; ++step) {
          fixture.pump();
          fixture.executor.runOne();
          const auto observed = std::async(std::launch::async, [&] {
                                  return take(fixture.model->observe());
                                }).get();

          if (observed.version != initial) {
            accepted = true;

            break;
          }
        }

        REQUIRE(accepted);
      }

      fixture.executor.reject = failure;
      fixture.settle();
      const auto state = take(fixture.input.status());

      CHECK(state.pendingCommands == 0);
      REQUIRE(state.result.has_value());
      REQUIRE(state.result->error.has_value());
      CHECK(state.result->error->background == failure);
      CHECK(state.result->receipt.has_value() == afterAcceptance);
      CHECK(state.result->outcome ==
            (afterAcceptance ? WindowedLineEditOutcome::APPLIED : WindowedLineEditOutcome::REFUSED));
      CHECK(readAll(fixture.model) == (afterAcceptance ? "Atail" : "tail"));
    }
  }
}

TEST_CASE("windowed editor viewport growth never maps an already mapped source offset twice") {
  class Sink final : public PaintContext {
  public:
    std::expected<void, TreeError> submit(std::span<const RenderCommand>) override {
      return {};
    }
  };

  ui::WindowedLineEditConfig config;

  config.options.maxWindowBytes = 4096;
  Fixture fixture(std::string(1000, 'x'), config);

  fixture.size = {11, 4};
  fixture.settle();
  const auto original = take(fixture.input.status());

  take(fixture.input.setSelection(original.version, {910, 910}));
  fixture.settle();
  Sink sink;

  take(fixture.app->tree().frame([&] {
    take(fixture.app->tree().paint(fixture.node, sink));
  }));
  std::uint64_t visibleFirst{};

  take(fixture.app->tree().read(fixture.node, [&](const WindowedLineEdit &widget) {
    const auto state = detail::WindowedLineEditAccess::shared(widget);

    REQUIRE(state->frame);
    REQUIRE(state->frame->text);
    std::int32_t column{};

    for (const auto &cluster : state->frame->text->graphemes()) {
      if (column + cluster.cells > state->scroll) {
        visibleFirst = state->frame->first + cluster.byte_begin;

        break;
      }

      column += cluster.cells;
    }
  }));

  REQUIRE(visibleFirst == 900);
  auto other = std::make_shared<Provider>();

  other->bytes = "other";
  take(fixture.input.setModel(document(other, fixture.budget)));
  fixture.settle();
  const std::string prefix(1000, 'a');
  const std::string middle(1000, 'b');

  externalChange(fixture.model, EditableTextReplacement{0, 0, prefix}, {0, 0});
  externalChange(fixture.model, EditableTextReplacement{1905, 1905, middle}, {0, 0});
  take(fixture.input.setModel(fixture.model));
  fixture.settle();
  const auto restored = take(fixture.input.status());

  REQUIRE(restored.result.has_value());
  CHECK_FALSE(restored.result->error.has_value());
  CHECK(restored.selection == EditableDocumentSelection{2910, 2910});
  CHECK(restored.visibleFirst <= restored.selection.cursor);
  CHECK(restored.visibleLast >= restored.selection.cursor);
}

TEST_CASE("windowed editor read-only routing preserves bytes and existing history") {
  ui::WindowedLineEditConfig config;

  config.options.readOnly = true;
  Fixture fixture("tail", config);

  externalChange(fixture.model, EditableTextReplacement{4, 4, "!"}, {0, 0});
  fixture.settle();
  const auto before = take(fixture.input.status());

  REQUIRE(before.canUndo);
  fixture.key(InputKey::RIGHT);
  fixture.settle();
  CHECK(take(fixture.input.status()).selection == EditableDocumentSelection{1, 1});
  fixture.text(U'A');
  fixture.event(PasteInputEvent{"BC"});
  fixture.key(InputKey::BACKSPACE);
  fixture.key(InputKey::DELETE_KEY);
  CHECK_FALSE(fixture.input.undo().has_value());
  CHECK_FALSE(fixture.input.redo().has_value());
  fixture.settle();
  const auto after = take(fixture.input.status());

  CHECK(readAll(fixture.model) == "tail!");
  CHECK(after.version == before.version);
  CHECK(after.canUndo == before.canUndo);
  CHECK(after.canRedo == before.canRedo);
  CHECK(after.selection == EditableDocumentSelection{1, 1});
  CHECK(after.pendingCommands == 0);
  CHECK_FALSE(fixture.provider->uiOperation.load());
}

TEST_CASE("windowed editor disabled routing preserves bytes and existing history") {
  Fixture fixture("tail");

  fixture.settle();
  fixture.text(U'A');
  fixture.settle();
  const auto before = take(fixture.input.status());

  REQUIRE(before.canUndo);
  take(fixture.app->tree().setEnabled(fixture.node, false));
  const InputEvent rejected = TextInputEvent{U'B', {}};

  CHECK_FALSE(take(fixture.scene->input(*fixture.app, rejected)));
  CHECK(take(fixture.app->router().dispatch(rejected)).status != DispatchStatus::HANDLED);
  CHECK_FALSE(fixture.input.undo().has_value());
  CHECK_FALSE(fixture.input.redo().has_value());
  fixture.settle();
  const auto disabled = take(fixture.input.status());

  CHECK(readAll(fixture.model) == "Atail");
  CHECK(disabled.version == before.version);
  CHECK(disabled.canUndo == before.canUndo);
  CHECK(disabled.canRedo == before.canRedo);
  CHECK(disabled.selection == before.selection);
  CHECK(disabled.pendingCommands == 0);
  take(fixture.app->tree().setEnabled(fixture.node, true));
  take(fixture.scene->focus(fixture.node));
  fixture.text(U'B');
  fixture.settle();
  CHECK(readAll(fixture.model) == "ABtail");
}

TEST_CASE("windowed editor rejects complete invalid or multiline insertion without truncation") {
  const std::array<std::string_view, 7> rejected{"A\xffZ",     "A\rZ",           "A\nZ",          "A\r\nZ",
                                                 "A\xc2\x85Z", "A\xe2\x80\xa8Z", "A\xe2\x80\xa9Z"};

  for (const auto payload : rejected) {
    INFO("payload byte count=", payload.size());
    Fixture fixture("tail");

    fixture.settle();
    const auto before = take(fixture.input.status());

    fixture.event(PasteInputEvent{std::string(payload)});
    fixture.settle();
    const auto after = take(fixture.input.status());

    REQUIRE(after.result.has_value());
    CHECK(after.result->command == WindowedLineEditCommand::INSERT);
    CHECK(after.result->outcome == WindowedLineEditOutcome::REFUSED);
    CHECK_FALSE(after.result->receipt.has_value());
    REQUIRE(after.result->error.has_value());
    REQUIRE(after.result->error->document.has_value());
    CHECK(after.result->error->document->code == TextDocumentError::INVALID_ARGUMENT);
    CHECK(readAll(fixture.model) == "tail");
    CHECK(after.version == before.version);
    CHECK(after.selection == before.selection);
    CHECK(after.canUndo == before.canUndo);
    CHECK(after.canRedo == before.canRedo);
  }
}

TEST_CASE("windowed editor unknown extent refuses absolute end but retains bounded editing") {
  for (const bool selectAll : {false, true}) {
    INFO("select all=", selectAll);
    ui::WindowedLineEditConfig config;

    config.options.maxWindowBytes = 256;
    Fixture fixture(
      "", config,
      [](Provider &provider) {
        provider.virtualBytes = true;
      },
      7);

    fixture.settle();
    fixture.key(InputKey::RIGHT);
    fixture.settle();
    const auto before = take(fixture.input.status());

    REQUIRE_FALSE(before.byteExtent.has_value());
    REQUIRE(before.selection == EditableDocumentSelection{1, 1});

    if (selectAll) {
      fixture.event(KeyEvent{InputKey::CHARACTER, U'a', {.control = true}, KeyAction::PRESS});
    } else {
      fixture.key(InputKey::END);
    }

    fixture.settle();
    const auto refused = take(fixture.input.status());

    REQUIRE(refused.result.has_value());
    CHECK(refused.result->command == (selectAll ? WindowedLineEditCommand::SELECT_ALL : WindowedLineEditCommand::END));
    CHECK(refused.result->outcome == WindowedLineEditOutcome::REFUSED);
    REQUIRE(refused.result->error.has_value());
    CHECK(refused.result->error->source == SourceError::UNSUPPORTED);
    CHECK_FALSE(refused.result->receipt.has_value());
    CHECK(refused.selection == before.selection);
    CHECK(refused.version == before.version);
    CHECK_FALSE(refused.byteExtent.has_value());
    fixture.text(U'Q');
    fixture.settle();
    const auto edited = take(fixture.input.status());

    REQUIRE(edited.result.has_value());
    CHECK(edited.result->receipt.has_value());

    if (edited.result->receipt) {
      CHECK(edited.result->receipt->changed);
    }
    CHECK(edited.selection == EditableDocumentSelection{2, 2});
    CHECK_FALSE(edited.byteExtent.has_value());
    CHECK(edited.visibleLast - edited.visibleFirst <= config.options.maxWindowBytes);
    CHECK(fixture.provider->readBytes < 32768);
    CHECK_FALSE(fixture.provider->uiOperation.load());
  }
}

TEST_CASE("windowed editor failed End cancels admitted dependants before accepting a fresh chain") {
  std::array<WindowedLineEditResult, 3> outcomes;
  std::size_t delivered{};
  ui::WindowedLineEditConfig config;

  config.options.maxWindowBytes = 256;
  config.result = [&](const WindowedLineEditResult &result) -> std::expected<void, TreeError> {
    if (result.command == WindowedLineEditCommand::END || result.command == WindowedLineEditCommand::INSERT) {
      REQUIRE(delivered < outcomes.size());
      outcomes[delivered++] = result;
    }

    return {};
  };
  Fixture fixture(
    "", config,
    [](Provider &provider) {
      provider.virtualBytes = true;
    },
    7);

  fixture.settle();
  fixture.key(InputKey::RIGHT);
  fixture.settle();
  fixture.key(InputKey::END);
  fixture.text(U'Q');
  fixture.settle();

  REQUIRE(delivered == 2);
  CHECK(outcomes[0].command == WindowedLineEditCommand::END);
  REQUIRE(outcomes[0].error.has_value());
  CHECK(outcomes[0].error->source == SourceError::UNSUPPORTED);
  CHECK_FALSE(outcomes[0].receipt.has_value());
  CHECK(outcomes[1].command == WindowedLineEditCommand::INSERT);
  REQUIRE(outcomes[1].error.has_value());
  REQUIRE(outcomes[1].error->document.has_value());
  CHECK(outcomes[1].error->document->code == TextDocumentError::STALE);
  CHECK_FALSE(outcomes[1].receipt.has_value());
  CHECK(take(fixture.input.status()).selection == EditableDocumentSelection{1, 1});
  fixture.text(U'R');
  fixture.settle();

  REQUIRE(delivered == 3);
  REQUIRE(outcomes[2].receipt.has_value());
  CHECK(outcomes[2].receipt->changed);
  CHECK_FALSE(outcomes[2].error.has_value());
  CHECK(take(fixture.input.status()).selection == EditableDocumentSelection{2, 2});
}

TEST_CASE("windowed editor public factory binds theme states and its natural style identity") {
  Fixture fixture("styled text");

  fixture.settle();
  ComputedStyle defaults;

  take(fixture.app->tree().read(fixture.node, [&](const WindowedLineEdit &editor) {
    defaults = editor.styleDefaults();
  }));

  const auto currentStyle = [&] {
    std::optional<ComputedStyle> computed;

    take(fixture.app->tree().read(fixture.node, [&](const WindowedLineEdit &editor) {
      if (editor.computedStyle()) {
        computed = editor.computedStyle()->flatten();
      }
    }));

    return computed;
  };

  for (const bool light : {false, true}) {
    INFO("light theme=", light);
    auto theme = light ? catppuccinLatteTheme() : nordTheme();
    const auto expected = resolveStyle(theme, StyleTarget{.type = "WindowedLineEdit", .control = true}, defaults);

    take(fixture.scene->theme(std::move(theme)));
    fixture.pump();
    const auto computed = currentStyle();

    CHECK(computed.has_value());

    if (!computed) {
      continue;
    }

    CHECK(computed->normal == expected.normal);
    CHECK(computed->focused == expected.focused);
    CHECK(computed->caret == expected.caret);
    CHECK(computed->selected == expected.selected);
    CHECK(computed->disabled == expected.disabled);
    CHECK(computed->focused.foreground == computed->normal.background);
    CHECK(computed->focused.background != computed->normal.background);
    CHECK(computed->caret.foreground == computed->focused.background);
    CHECK(computed->caret.background == computed->normal.background);
    CHECK(computed->selected.background != computed->normal.background);
    CHECK(computed->disabled.foreground != computed->normal.foreground);
  }

  const auto rules = take(parsePss("WindowedLineEdit { italic:true; } Control { min-width:17; } "
                                   "WindowedLineEdit:caret { background:#010203; } "
                                   "WindowedLineEdit:disabled { underline:true; }"));

  take(fixture.scene->enableStyleLayers());
  auto layer = fixture.scene->addLayer(StyleTier::APPLICATION, "editor identity", rules);
  const auto *treeError = layer ? nullptr : std::get_if<TreeError>(&layer.error().cause);
  const auto *styleError = layer ? nullptr : std::get_if<StyleError>(&layer.error().cause);

  INFO("layer cause variant=", layer ? -1 : static_cast<int>(layer.error().cause.index()));
  INFO("layer tree code=", treeError ? static_cast<int>(*treeError) : -1);
  INFO("layer style code=", styleError ? static_cast<int>(styleError->cause) : -1);
  INFO("style message=", styleError ? styleError->message : std::string_view{});
  INFO("style line=", styleError ? styleError->line : 0, " column=", styleError ? styleError->column : 0);
  INFO("style property=", styleError ? styleError->propertyName() : std::string_view{});
  take(std::move(layer));
  fixture.pump();
  const auto styled = currentStyle();

  REQUIRE(styled.has_value());
  CHECK(styled->normal.italic);
  CHECK(styled->minWidth == 17);
  CHECK(styled->caret.background == RgbColor{1, 2, 3});
  CHECK(styled->disabled.underline);
}

namespace {
void refuseRefreshResolution(Fixture &fixture) {
  take(fixture.input.refresh());
  fixture.pump();
  REQUIRE(fixture.executor.job);
  const auto available = fixture.budget->options().maxWork - fixture.budget->usage().work;
  auto held = take(fixture.budget->reserve({0, 0, available, 0}));

  fixture.executor.runOne();
  fixture.pump();
  held = {};
  fixture.settle();
  const auto failed = take(fixture.input.status());

  REQUIRE(failed.result.has_value());
  REQUIRE(failed.result->error.has_value());
  CHECK(failed.result->error->source == SourceError::WOULD_BLOCK);
}

class RecordingClipboard final : public Clipboard {
public:
  std::size_t writes{};
  std::string contents;
  std::function<void()> written;

  std::expected<std::string, TreeError> read(std::size_t) override {
    return contents;
  }

  std::expected<void, TreeError> write(std::string_view bytes) override {
    ++writes;
    contents = bytes;

    if (written) {
      written();
    }

    return {};
  }
};
} // namespace

TEST_CASE("windowed editor failed refresh preserves selection provenance "
          "through status and model cache") {
  for (const bool roundTrip : {false, true}) {
    INFO("model round trip=", roundTrip);
    Fixture fixture("abcdef");

    fixture.settle();
    take(fixture.input.setSelection(take(fixture.input.status()).version, {4, 2}));
    fixture.settle();
    const auto original = take(fixture.input.status());

    externalChange(fixture.model, EditableTextReplacement{0, 0, "XYZ"}, {0, 0});
    refuseRefreshResolution(fixture);
    const auto failed = take(fixture.input.status());

    CHECK(failed.version == original.version);
    CHECK(failed.selection == original.selection);
    CHECK(failed.byteExtent == original.byteExtent);
    CHECK(failed.canUndo == original.canUndo);
    CHECK(failed.canRedo == original.canRedo);
    CHECK(failed.dirty == original.dirty);

    if (!roundTrip) {
      fixture.text(U'Q');
      fixture.settle();
      const auto refused = take(fixture.input.status());

      REQUIRE(refused.result.has_value());
      CHECK_FALSE(refused.result->receipt.has_value());
      REQUIRE(refused.result->error.has_value());
      REQUIRE(refused.result->error->document.has_value());
      CHECK(refused.result->error->document->code == TextDocumentError::STALE);
      CHECK(readAll(fixture.model) == "XYZabcdef");

      continue;
    }

    externalChange(fixture.model, EditableTextReplacement{0, 0, "!"}, {0, 0});
    refuseRefreshResolution(fixture);
    const auto repeated = take(fixture.input.status());

    CHECK(repeated.version == original.version);
    CHECK(repeated.selection == original.selection);
    auto other = std::make_shared<Provider>();

    other->bytes = "other";
    take(fixture.input.setModel(document(other, fixture.budget)));
    fixture.settle();
    take(fixture.input.setModel(fixture.model));
    fixture.settle();
    const auto restored = take(fixture.input.status());

    REQUIRE(restored.result.has_value());
    CHECK_FALSE(restored.result->error.has_value());
    CHECK(restored.selection == EditableDocumentSelection{8, 6});
    CHECK(restored.version != original.version);
    fixture.text(U'R');
    fixture.settle();
    CHECK(readAll(fixture.model) == "!XYZabRef");
    CHECK_FALSE(fixture.provider->uiOperation.load());
  }
}

TEST_CASE("windowed editor clipboard delivery occurs once when continuation is "
          "permanently refused") {
  for (const bool cut : {false, true}) {
    for (const auto refusal : {BackgroundError::NO_MEMORY, BackgroundError::CLOSED}) {
      INFO("cut=", cut, " refusal=", static_cast<int>(refusal));
      auto clipboard = std::make_shared<RecordingClipboard>();
      ui::WindowedLineEditConfig config;

      config.clipboard = clipboard;
      Fixture fixture("abcdef", config);

      fixture.settle();
      take(fixture.input.setSelection(take(fixture.input.status()).version, {4, 2}));
      fixture.settle();
      const auto before = take(fixture.input.status());

      clipboard->written = [&] {
        fixture.executor.reject = refusal;
        clipboard->contents = "newer clipboard value";
      };
      fixture.event(KeyEvent{InputKey::CHARACTER, cut ? U'x' : U'c', {.control = true}, KeyAction::PRESS});
      fixture.settle();
      const auto after = take(fixture.input.status());

      CHECK(clipboard->writes == 1);
      CHECK(clipboard->contents == "newer clipboard value");
      CHECK(readAll(fixture.model) == "abcdef");
      CHECK(after.version == before.version);
      CHECK(after.selection == before.selection);
      REQUIRE(after.result.has_value());
      CHECK_FALSE(after.result->receipt.has_value());
      REQUIRE(after.result->error.has_value());
      CHECK(after.result->error->background == refusal);
    }
  }
}

TEST_CASE("windowed editor reveals the complete wide grapheme beneath the caret") {
  class Sink final : public PaintContext {
  public:
    std::vector<RenderCommand> commands;

    std::expected<void, TreeError> submit(std::span<const RenderCommand> values) override {
      for (const auto &command : values) {
        commands.emplace_back(command);
      }

      return {};
    }
  };

  Fixture fixture("abc界d");

  fixture.size = {4, 1};
  fixture.settle();
  fixture.key(InputKey::RIGHT);
  fixture.key(InputKey::RIGHT);
  fixture.key(InputKey::RIGHT);
  fixture.settle();
  CHECK(take(fixture.input.status()).selection == EditableDocumentSelection{3, 3});
  std::optional<CellBuffer> buffer;

  take(fixture.app->tree().frame([&] {
    Sink sink;

    take(fixture.app->tree().paint(fixture.node, sink));
    buffer.emplace(take(renderFullFrame({4, 1}, sink.commands)));
  }));
  REQUIRE(buffer.has_value());
  CHECK(take(buffer->at({2, 0})).glyph == "界");
  CHECK(take(buffer->at({3, 0})).cell.kind == CellKind::CONTINUATION);
  CHECK(take(buffer->at({2, 0})).style.underline);
}

TEST_CASE("windowed editor fresh projection never reuses a failed viewport "
          "origin revision") {
  auto provider = std::make_shared<Provider>();

  provider->bytes = std::string(1000, 'x');
  auto budget = take(SourceBudget::create());
  auto model = document(provider, budget, 7);

  std::async(std::launch::async, [=] {
    auto retained = take(budget->reserve({detail::WINDOWED_EDITOR_METADATA_BYTES, 0, 0, 1}));
    WindowedLineEditOptions options;

    options.maxWindowBytes = 128;
    detail::WindowedEditorWorker worker(std::move(retained), model, options, {}, {1, 1});
    std::uint64_t sequence{};
    const auto makeCommand = [&](WindowedLineEditCommand kind, std::string_view text = {}) {
      auto command = std::make_shared<detail::WindowedEditorCommand>();

      command->credit = take(budget->reserve({detail::WINDOWED_EDITOR_METADATA_BYTES + text.size(), 0, 0, 0}));
      command->kind = kind;
      command->sequence = ++sequence;
      command->version = worker.observation.version;
      command->size = text.size();

      if (!text.empty()) {
        command->bytes = std::make_unique<char[]>(text.size());
        std::copy(text.begin(), text.end(), command->bytes.get());
      }

      return command;
    };
    const auto until = [&](auto complete) {
      for (std::size_t turn = 0; turn < 4096 && !complete(); ++turn) {
        worker.ready.store(false, std::memory_order_release);
        worker.turn({});
      }

      REQUIRE(complete());
    };

    worker.start(makeCommand(WindowedLineEditCommand::REFRESH), 8);
    until([&] {
      return worker.terminal;
    });
    REQUIRE_FALSE(worker.result.error.has_value());
    auto select = makeCommand(WindowedLineEditCommand::SELECT);

    select->selection = {500, 500};
    worker.start(select, 8);
    until([&] {
      return worker.terminal;
    });
    REQUIRE_FALSE(worker.result.error.has_value());
    worker.start(makeCommand(WindowedLineEditCommand::REFRESH), 8);
    until([&] {
      return worker.terminal || worker.phase == detail::WindowedEditorWorker::Phase::PROJECT_RIGHT;
    });
    REQUIRE_FALSE(worker.terminal);
    REQUIRE(worker.phase == detail::WindowedEditorWorker::Phase::PROJECT_RIGHT);
    REQUIRE(worker.rawSize == worker.rawGoal);
    REQUIRE(worker.viewportVersion.has_value());
    const auto available = budget->options().maxBytes - budget->usage().bytes;
    auto held = take(budget->reserve({available, 0, 0, 0}));

    worker.ready.store(false, std::memory_order_release);
    worker.turn({});
    REQUIRE(worker.terminal);
    REQUIRE(worker.result.error.has_value());
    CHECK(worker.result.error->source == SourceError::WOULD_BLOCK);
    held = {};
    // Emulate the UI's empty-FIFO handoff; the next input is a fresh chain.
    worker.chainFailed = false;
    const std::string payload(512, 'a');
    auto insert = makeCommand(WindowedLineEditCommand::INSERT, payload);

    worker.start(insert, 8);
    until([&] {
      return worker.terminal;
    });
    REQUIRE(insert->receipt.has_value());
    CHECK(insert->receipt->changed);
    CHECK_FALSE(worker.result.error.has_value());
    CHECK(worker.selection == EditableDocumentSelection{1012, 1012});
    REQUIRE(worker.frame);
    CHECK(worker.frame->version == insert->receipt->version);
    CHECK(worker.frame->first <= worker.selection.cursor);
    CHECK(worker.frame->last >= worker.selection.cursor);
    CHECK(worker.frame->last - worker.frame->first <= options.maxWindowBytes);
  }).get();
  CHECK_FALSE(provider->uiOperation.load());
}

TEST_CASE("windowed editor successful Unicode Copy and Cut acknowledge before "
          "mutation") {
  const std::string original = "αé界Z";
  const std::string selected = "é界";

  for (const bool cut : {false, true}) {
    INFO("cut=", cut);
    auto clipboard = std::make_shared<RecordingClipboard>();
    ui::WindowedLineEditConfig config;

    config.clipboard = clipboard;
    Fixture fixture(
      original, config,
      [](Provider &provider) {
        provider.shortRead = 1;
      },
      7);

    fixture.settle();
    take(fixture.input.setSelection(take(fixture.input.status()).version, {8, 2}));
    fixture.settle();
    const auto before = take(fixture.input.status());

    clipboard->written = [&] {
      CHECK(readAll(fixture.model) == original);
      CHECK(take(fixture.input.status()).version == before.version);
    };
    fixture.event(KeyEvent{InputKey::CHARACTER, cut ? U'x' : U'c', {.control = true}, KeyAction::PRESS});

    for (std::size_t turn = 0; turn < 512 && !clipboard->writes; ++turn) {
      fixture.pump();

      if (!clipboard->writes) {
        fixture.executor.runOne();
      }
    }

    REQUIRE(clipboard->writes == 1);
    CHECK(clipboard->contents == selected);
    CHECK(readAll(fixture.model) == original);
    fixture.settle();
    const auto after = take(fixture.input.status());

    REQUIRE(after.result.has_value());
    CHECK_FALSE(after.result->error.has_value());

    if (!cut) {
      CHECK(after.result->outcome == WindowedLineEditOutcome::COPIED);
      CHECK_FALSE(after.result->receipt.has_value());
      CHECK(after.version == before.version);
      CHECK(after.selection == before.selection);
      CHECK(after.canUndo == before.canUndo);
      CHECK(after.canRedo == before.canRedo);
      CHECK(readAll(fixture.model) == original);
    } else {
      CHECK(after.result->outcome == WindowedLineEditOutcome::APPLIED);
      REQUIRE(after.result->receipt.has_value());
      CHECK(after.result->receipt->changed);
      CHECK(after.selection == EditableDocumentSelection{2, 2});
      CHECK(after.result->receipt->selection == after.selection);
      CHECK(readAll(fixture.model) == "αZ");
      take(fixture.input.undo());
      fixture.settle();
      CHECK(readAll(fixture.model) == original);
      CHECK(take(fixture.input.status()).selection == before.selection);
    }

    CHECK(clipboard->writes == 1);
    CHECK_FALSE(fixture.provider->uiOperation.load());
  }
}

TEST_CASE("windowed editor clipboard refuses malformed hidden UTF8 before invoking the service") {
  for (const bool truncated : {false, true}) {
    for (const bool cut : {false, true}) {
      INFO("truncated sequence=", truncated, " cut=", cut);
      std::string original(512, 'a');

      original[256] = truncated ? '\xe2' : '\xff';

      if (truncated) {
        original[257] = '\x82';
      }

      auto clipboard = std::make_shared<RecordingClipboard>();
      ui::WindowedLineEditConfig config;

      config.clipboard = clipboard;
      config.options.maxWindowBytes = 32;
      config.options.proof.maxStepBytes = 1;
      Fixture fixture(
        original, config,
        [](Provider &provider) {
          provider.shortRead = 1;
        },
        7);

      fixture.settle();
      take(fixture.input.setSelection(take(fixture.input.status()).version, {512, 64}));
      fixture.settle();
      const auto before = take(fixture.input.status());

      REQUIRE(before.selection == EditableDocumentSelection{512, 64});
      fixture.event(KeyEvent{InputKey::CHARACTER, cut ? U'x' : U'c', {.control = true}, KeyAction::PRESS});

      for (std::size_t turn = 0; turn < 2048; ++turn) {
        fixture.pump();
        fixture.executor.runOne();
        fixture.pump();

        if (!take(fixture.input.status()).pendingCommands && !fixture.executor.job) {
          break;
        }
      }

      const auto refused = take(fixture.input.status());

      REQUIRE(refused.pendingCommands == 0);
      CHECK(clipboard->writes == 0);
      CHECK(readAll(fixture.model) == original);
      CHECK(refused.version == before.version);
      CHECK(refused.selection == before.selection);
      CHECK(refused.canUndo == before.canUndo);
      CHECK(refused.canRedo == before.canRedo);
      REQUIRE(refused.result.has_value());
      CHECK_FALSE(refused.result->receipt.has_value());
      REQUIRE(refused.result->error.has_value());
      REQUIRE(refused.result->error->document.has_value());
      CHECK(refused.result->error->document->textKind == TextErrorKind::INVALID_UTF8);
      CHECK(refused.result->error->document->byteOffset == 256);
      CHECK_FALSE(fixture.provider->uiOperation.load());
    }
  }
}

TEST_CASE("windowed editor clipboard accepts source separators across one-byte Unicode reads") {
  const std::string original = "α\né\r\n"
                               "\xc2\x85\xe2\x80\xa8\xe2\x80\xa9"
                               "界😀Z";
  auto clipboard = std::make_shared<RecordingClipboard>();
  ui::WindowedLineEditConfig config;

  config.clipboard = clipboard;
  config.options.proof.maxStepBytes = 1;
  Fixture fixture(
    original, config,
    [](Provider &provider) {
      provider.shortRead = 1;
    },
    7);

  fixture.settle();
  fixture.event(KeyEvent{InputKey::CHARACTER, U'a', {.control = true}, KeyAction::PRESS});
  fixture.settle();
  const auto before = take(fixture.input.status());

  fixture.event(KeyEvent{InputKey::CHARACTER, U'c', {.control = true}, KeyAction::PRESS});
  fixture.settle();
  const auto copied = take(fixture.input.status());

  CHECK(clipboard->writes == 1);
  CHECK(clipboard->contents == original);
  REQUIRE(copied.result.has_value());
  CHECK(copied.result->outcome == WindowedLineEditOutcome::COPIED);
  CHECK_FALSE(copied.result->error.has_value());
  CHECK(copied.version == before.version);
  CHECK(copied.canUndo == before.canUndo);
  CHECK(copied.canRedo == before.canRedo);
}

TEST_CASE("windowed editor interrupted partial refresh never publishes mixed selection provenance") {
  const std::string regional = "🇦";
  std::string original = "head|";

  for (std::size_t index = 0; index < 64; ++index) {
    original += regional;
  }

  original += "|tail";

  for (const int interruption : {0, 1, 2}) {
    INFO("interruption: work refusal=0 cancel=1 foreign revision=2: ", interruption);
    ui::WindowedLineEditConfig config;

    config.options.maxWindowBytes = 32;
    config.options.proof.maxStepBytes = 1;
    Fixture fixture(
      original, config,
      [](Provider &provider) {
        provider.shortRead = 1;
      },
      1);

    fixture.settle("initial");
    take(fixture.input.setSelection(take(fixture.input.status()).version, {4, 133}));
    fixture.settle("select");
    const auto before = take(fixture.input.status());

    externalChange(fixture.model, EditableTextReplacement{0, 0, "XX"}, {0, 0});
    fixture.provider->lastReadOffset = std::numeric_limits<std::uint64_t>::max();
    take(fixture.input.refresh());

    for (std::size_t turn = 0; turn < 512; ++turn) {
      fixture.pump();
      fixture.executor.runOne();
      fixture.pump();
      const auto offset = fixture.provider->lastReadOffset.load();

      // Reads near the RI anchor cannot come from the already mapped ASCII cursor.
      if (offset >= 100 && offset != std::numeric_limits<std::uint64_t>::max()) {
        break;
      }
    }

    REQUIRE(fixture.provider->lastReadOffset >= 100);
    REQUIRE(fixture.provider->lastReadOffset != std::numeric_limits<std::uint64_t>::max());
    REQUIRE(take(fixture.input.status()).pendingCommands == 1);
    REQUIRE(fixture.executor.job);
    SourceCredit held;

    if (interruption == 0) {
      held = take(fixture.budget->reserve({0, 0, fixture.budget->options().maxWork - fixture.budget->usage().work, 0}));
    } else if (interruption == 1) {
      fixture.executor.cancelNext = true;
    } else {
      externalChange(fixture.model, EditableTextReplacement{0, 0, "!"}, {0, 0});
    }

    fixture.executor.runOne();
    fixture.pump();
    held = {};
    fixture.settle("interruption drain");
    const auto failed = take(fixture.input.status());

    REQUIRE(failed.result.has_value());
    REQUIRE(failed.result->error.has_value());
    CHECK(failed.version == before.version);
    CHECK(failed.selection == before.selection);
    CHECK(failed.byteExtent == before.byteExtent);
    CHECK(failed.canUndo == before.canUndo);
    CHECK(failed.canRedo == before.canRedo);

    if (interruption == 0) {
      auto other = std::make_shared<Provider>();

      other->bytes = "other";
      take(fixture.input.setModel(document(other, fixture.budget)));
      fixture.settle("cache B");
      take(fixture.input.setModel(fixture.model));
    } else {
      take(fixture.input.refresh());
    }

    fixture.settle(interruption == 0 ? "cache A recovery" : "direct refresh recovery");
    const auto recovered = take(fixture.input.status());
    const std::uint64_t shift = interruption == 2 ? 3 : 2;

    REQUIRE(recovered.result.has_value());
    CHECK_FALSE(recovered.result->error.has_value());
    CHECK(recovered.selection == EditableDocumentSelection{4 + shift, 133 + shift});
    fixture.text(U'Q');
    fixture.settle("final edit", 2048, true);
    std::string expected = interruption == 2 ? "!XXheadQ" : "XXheadQ";

    for (std::size_t index = 0; index < 32; ++index) {
      expected += regional;
    }

    expected += "|tail";
    CHECK(readAll(fixture.model) == expected);
    CHECK_FALSE(fixture.provider->uiOperation.load());
  }
}

TEST_CASE("windowed editor cancelled Cut resets an unfinished clipboard scalar before fresh Copy") {
  std::string original = "😀";

  original.append(508, 'a');
  auto clipboard = std::make_shared<RecordingClipboard>();
  ui::WindowedLineEditConfig config;

  config.clipboard = clipboard;
  config.options.maxWindowBytes = 32;
  config.options.proof.maxStepBytes = 1;
  Fixture fixture(
    original, config,
    [](Provider &provider) {
      provider.shortRead = 1;
    },
    1);

  fixture.settle();
  fixture.event(KeyEvent{InputKey::CHARACTER, U'a', {.control = true}, KeyAction::PRESS});
  fixture.settle();
  const auto before = take(fixture.input.status());

  fixture.provider->lastReadOffset = std::numeric_limits<std::uint64_t>::max();
  fixture.event(KeyEvent{InputKey::CHARACTER, U'x', {.control = true}, KeyAction::PRESS});

  for (std::size_t turn = 0; turn < 64 && fixture.provider->lastReadOffset != 0; ++turn) {
    fixture.pump();
    fixture.executor.runOne();
    fixture.pump();
  }

  REQUIRE(fixture.provider->lastReadOffset == 0);
  REQUIRE(take(fixture.input.status()).pendingCommands == 1);
  // Exactly one byte of a four-byte scalar was copied. The decoder's carry is incomplete.
  fixture.executor.cancelNext = true;
  fixture.settle();
  const auto cancelled = take(fixture.input.status());

  CHECK(clipboard->writes == 0);
  CHECK(readAll(fixture.model) == original);
  CHECK(cancelled.version == before.version);
  CHECK(cancelled.canUndo == before.canUndo);
  CHECK(cancelled.canRedo == before.canRedo);
  REQUIRE(cancelled.result.has_value());
  CHECK_FALSE(cancelled.result->receipt.has_value());
  REQUIRE(cancelled.result->error.has_value());
  CHECK(cancelled.result->error->source == SourceError::CANCELLED);
  take(fixture.input.setSelection(before.version, {8, 4}));
  fixture.settle();
  fixture.event(KeyEvent{InputKey::CHARACTER, U'c', {.control = true}, KeyAction::PRESS});
  fixture.settle();
  const auto copied = take(fixture.input.status());

  CHECK(clipboard->writes == 1);
  CHECK(clipboard->contents == "aaaa");
  REQUIRE(copied.result.has_value());
  CHECK(copied.result->outcome == WindowedLineEditOutcome::COPIED);
  CHECK_FALSE(copied.result->error.has_value());
  CHECK(readAll(fixture.model) == original);
}

TEST_CASE("windowed editor private clipboard leaf refuses unfinished UTF8 at selected payload end") {
  auto provider = std::make_shared<Provider>();

  provider->bytes = std::string(23, 'a');
  provider->bytes.push_back(static_cast<char>(0xe2));
  provider->bytes.push_back(static_cast<char>(0x82));
  provider->shortRead = 1;
  auto budget = take(SourceBudget::create());
  auto model = document(provider, budget, 1);

  std::async(std::launch::async, [=] {
    const auto before = take(model->observe());
    WindowedLineEditOptions options;

    options.proof.maxStepBytes = 1;
    auto retained = take(budget->reserve({detail::WINDOWED_EDITOR_METADATA_BYTES, 0, 0, 1}));
    detail::WindowedEditorWorker worker(std::move(retained), model, options, {}, {1, 1});
    auto command = std::make_shared<detail::WindowedEditorCommand>();

    command->credit = take(budget->reserve({detail::WINDOWED_EDITOR_METADATA_BYTES, 0, 0, 0}));
    command->kind = WindowedLineEditCommand::CUT;
    command->sequence = 1;
    worker.start(command, 8);
    worker.observation = before;
    worker.selection = {25, 23};
    worker.initialized = true;
    worker.editFirst = 23;
    worker.editLast = 25;
    worker.clipboardSize = 2;
    worker.clipboardCredit = take(budget->reserve({4096 + worker.clipboardSize, 0, 0, 0}));
    worker.clipboardBytes = std::make_unique<char[]>(worker.clipboardSize);
    worker.phase = detail::WindowedEditorWorker::Phase::CLIPBOARD_READ;

    // Private leaf coverage only: normal endpoint proof rejects this malformed EOF first.
    for (std::size_t turn = 0; turn < 16 && !worker.terminal && !worker.clipboardReady; ++turn) {
      worker.ready.store(false, std::memory_order_release);
      worker.turn({});
    }

    CHECK(worker.terminal);
    CHECK_FALSE(worker.clipboardReady);
    CHECK_FALSE(command->receipt.has_value());
    REQUIRE(worker.result.error.has_value());
    REQUIRE(worker.result.error->document.has_value());
    CHECK(worker.result.error->document->textKind == TextErrorKind::INVALID_UTF8);
    CHECK(worker.result.error->document->byteOffset == 23);
    CHECK(take(model->observe()).version == before.version);
  }).get();
  CHECK_FALSE(provider->uiOperation.load());
}
