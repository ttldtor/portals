// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>
#include <portals/ui.hpp>
#include <portals/ui_file_dialog.hpp>

#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <iostream>
#include <source_location>
#include <thread>

namespace allocationFailure {
thread_local std::ptrdiff_t remaining = -1;
thread_local unsigned hits{};
} // namespace allocationFailure

void *operator new(std::size_t size) {
  if (allocationFailure::remaining == 0) {
    allocationFailure::remaining = -1;
    ++allocationFailure::hits;
    throw std::bad_alloc();
  }

  if (allocationFailure::remaining > 0) {
    --allocationFailure::remaining;
  }

  if (auto *value = std::malloc(size ? size : 1)) {
    return value;
  }

  throw std::bad_alloc();
}

void operator delete(void *value) noexcept {
  std::free(value);
}

void operator delete(void *value, std::size_t) noexcept {
  std::free(value);
}

void *operator new[](std::size_t size) {
  return ::operator new(size);
}

void operator delete[](void *value) noexcept {
  ::operator delete(value);
}

void operator delete[](void *value, std::size_t) noexcept {
  ::operator delete(value);
}

void *operator new(std::size_t size, const std::nothrow_t &) noexcept {
  try {
    return ::operator new(size);
  } catch (...) {
    return nullptr;
  }
}

void *operator new[](std::size_t size, const std::nothrow_t &) noexcept {
  try {
    return ::operator new[](size);
  } catch (...) {
    return nullptr;
  }
}

void operator delete(void *value, const std::nothrow_t &) noexcept {
  ::operator delete(value);
}

void operator delete[](void *value, const std::nothrow_t &) noexcept {
  ::operator delete[](value);
}

namespace {
using namespace portals;

template <class T, class E>
T take(std::expected<T, E> value, std::source_location where = std::source_location::current()) {
  if (!value) {
    std::cerr << "failure caller=" << where.line();
    if constexpr (std::same_as<E, TreeError>) {
      std::cerr << " tree=" << static_cast<int>(value.error());
    }
    std::cerr << "\n";
  }
  REQUIRE(value);

  if constexpr (!std::is_void_v<T>) {
    return std::move(*value);
  }
}

template <class T> void expectError(const std::expected<T, TreeError> &value, TreeError expected) {
  REQUIRE_FALSE(value);
  CHECK(value.error() == expected);
}

class Executor final : public BackgroundExecutor {
public:
  std::vector<std::shared_ptr<BackgroundJob>> jobs;
  bool reject{};
  bool failAfterSubmit{};

  std::expected<BackgroundTicket, BackgroundError> submit(std::unique_ptr<BackgroundJob> &job) override {
    if (reject) {
      return std::unexpected(BackgroundError::WOULD_BLOCK);
    }

    jobs.emplace_back(std::move(job));
    auto ticket = BackgroundTicket(jobs.back());

    if (std::exchange(failAfterSubmit, false)) {
      allocationFailure::remaining = 0;
    }

    return ticket;
  }

  void service() noexcept override {
  }

  std::uint64_t capacityEpoch() const noexcept override {
    return 1;
  }

  void finish(std::size_t index) {
    const auto job = jobs.at(index);
    std::thread worker([job] {
      job->run(job->stopToken());
      (void)job->publish();
    });

    worker.join();
    jobs[index].reset();
  }
};

class Terminal final : public ApplicationReadyTerminal {
public:
  bool closed{};
  std::size_t pending{};
  CellSize viewport{80, 24};
  std::optional<CellSize> resized;

  TerminalRead poll(std::stop_token) override {
    if (resized) {
      return {.status = TerminalStatus::PROGRESS, .resized = std::exchange(resized, std::nullopt)};
    }

    return {TerminalStatus::DEADLINE};
  }

  std::expected<CellSize, TerminalError> size() const override {
    return viewport;
  }

  std::expected<void, TerminalError> submit(std::string bytes) override {
    pending = bytes.size();
    return {};
  }

  TerminalWrite flushReady(std::stop_token) override {
    const auto count = std::exchange(pending, 0);
    return {TerminalStatus::PROGRESS, count, 0, {}};
  }

  std::expected<void, TerminalError> close() noexcept override {
    closed = true;
    return {};
  }
};

struct Fixture {
  std::filesystem::path root;
  Executor executor;
  Terminal terminal;
  SchedulerTime now{};
  std::unique_ptr<Application> app;
  std::unique_ptr<ManagedScene> scene;
  ui::FileDialog chooser;
  ui::Ref<Button> opener;
  ui::Ref<Dialog> layer;
  std::vector<FileDialogResult> results;

  explicit Fixture(FileDialogMode mode = FileDialogMode::OPEN_FILE, bool asPathPicker = false,
                   std::size_t pageSize = 2048, std::vector<std::string> suffixes = {}) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();

    root = std::filesystem::temp_directory_path() / ("portals-ui-file-dialog-" + std::to_string(stamp));
    REQUIRE(std::filesystem::create_directory(root));
    REQUIRE(std::filesystem::create_directory(root / "empty"));
    std::ofstream(root / "book.pdf") << "original test fixture";

    ApplicationOptions options;

    options.backgroundExecutor = &executor;
    app = take(Application::create(options, {[](void *value) noexcept {
                                               return *static_cast<SchedulerTime *>(value);
                                             },
                                             &now}));
    scene = take(ManagedScene::create(*app));

    ui::Ref<Row> pickerField;

    if (asPathPicker) {
      const auto initial = mode == FileDialogMode::OPEN_FILE ? root / "book.pdf" : root;
      auto picker = ui::pathPicker(initial, {.mode = mode, .initialDirectory = root}, [&](std::filesystem::path value) {
        results.push_back({value});
      });

      take(ui::mount(*scene, ui::overlayHost(std::move(picker.field).reference(pickerField),
                                             std::move(picker.layer).reference(layer))));
    } else {
      take(ui::mount(
        *scene,
        ui::overlayHost(
          ui::button(opener, "Open",
                     [picker = chooser] {
                       return picker.open();
                     }),
          ui::fileDialog(
            chooser, {.mode = mode, .initialDirectory = root, .suffixes = std::move(suffixes), .maxEntries = pageSize},
            [&](FileDialogResult value) {
              results.push_back(std::move(value));
            })
            .reference(layer))));
    }
    take(app->start(*scene, terminal));
    step();
    if (asPathPicker) {
      const auto field = take(app->tree().inspect(pickerField.node()));

      REQUIRE(field.children.size() == 2);
      take(app->router().setFocus(field.children.front()));
    } else {
      take(opener.focus());
    }
  }

  ~Fixture() {
    if (app) {
      app->requestStop();
      (void)app->step();
    }

    scene.reset();
    app.reset();
    std::error_code ignored;

    std::filesystem::remove_all(root, ignored);
  }

  void retireScene() {
    if (app) {
      app->requestStop();
      (void)app->step();
    }

    scene.reset();
    app.reset();
  }

  void step() {
    now += 40;
    take(app->step());
  }

  void resize(CellSize viewport) {
    terminal.viewport = viewport;
    terminal.resized = viewport;
    step();
    step();
  }

  void load() {
    take(chooser.open());
    REQUIRE_FALSE(executor.jobs.empty());
    executor.finish(executor.jobs.size() - 1);
    step();
    step();
  }

  void input(const InputEvent &event) {
    if (!take(scene->input(*app, event))) {
      take(app->router().dispatch(event));
    }
  }

  void key(InputKey value) {
    input(KeyEvent{value, {}, {}, KeyAction::PRESS});
    step();
  }

  void type(std::string value) {
    input(KeyEvent{InputKey::CHARACTER, U'a', {.control = true}, KeyAction::PRESS});
    input(PasteInputEvent{std::move(value)});
    key(InputKey::ENTER);
  }

  /** @brief Check inherited presentation visibility without relying on stale arranged bounds.
   * @param node Mounted node whose ancestors belong to this fixture's scene.
   * @return True only when the node and every owning ancestor are visible.
   */
  bool visible(Node<Widget> node) {
    while (node != Node<Widget>{}) {
      const auto current = take(app->tree().inspect(node));

      if (!current.visible)
        return false;

      node = current.parent;
    }

    return true;
  }

  /** @brief Find the active presentation of a labelled control.
   * @param caption Exact user-visible caption.
   * @param visibleOnly Ignore the hidden wide/narrow counterpart unless false.
   * @return Mounted matching node; a missing control fails the scenario.
   */
  Node<Widget> button(std::string_view caption, bool visibleOnly = true) {
    std::vector<Node<Widget>> pending{layer.node()};

    while (!pending.empty()) {
      const auto node = pending.back();

      pending.pop_back();
      bool matches{};

      take(app->tree().read(node, [&](const Widget &widget) {
        const auto *button = dynamic_cast<const Button *>(&widget);

        matches = button && button->text().bytes() == caption;
      }));

      if (matches && (!visibleOnly || visible(node))) {
        return node;
      }

      const auto current = take(app->tree().inspect(node));

      pending.insert(pending.end(), current.children.begin(), current.children.end());
    }

    FAIL("Button was not mounted: " << caption);
    return {};
  }

  void clickButton(std::string_view caption) {
    take(app->router().setFocus(button(caption)));
    key(InputKey::ENTER);
  }

  void focusRows() {
    constexpr std::size_t MAX_FOCUS_STEPS = 32;

    for (std::size_t step = 0; step < MAX_FOCUS_STEPS; ++step) {
      key(InputKey::TAB);
      const auto focused = take(app->router().focused());
      bool listing{};

      take(app->tree().read(focused, [&](const Widget &widget) {
        // LineEdit is a separate Widget branch; the bound list is the only
        // remaining focusable extension after controls and editors are excluded.
        listing =
          dynamic_cast<const Control *>(&widget) == nullptr && dynamic_cast<const LineEdit *>(&widget) == nullptr;
      }));

      if (listing) {
        return;
      }
    }

    FAIL("The dialog list was not reachable through Tab");
  }

  Node<Widget> editor(std::string_view caption) {
    std::vector<Node<Widget>> pending{layer.node()};

    for (std::size_t index = 0; index < pending.size(); ++index) {
      const auto node = pending[index];
      const auto info = take(app->tree().inspect(node));
      bool labelled{};
      Node<Widget> editor;

      for (const auto child : info.children) {
        take(app->tree().read(child, [&](const Widget &widget) {
          if (const auto *label = dynamic_cast<const Label *>(&widget)) {
            labelled = labelled || label->text().bytes() == caption;
          }

          if (dynamic_cast<const LineEdit *>(&widget)) {
            editor = child;
          }
        }));
      }

      if (labelled && editor != Node<Widget>{}) {
        return editor;
      }

      pending.insert(pending.end(), info.children.begin(), info.children.end());
    }

    FAIL("Labelled editor was not mounted: " << caption);
    return {};
  }

  void focusEditor(std::string_view caption) {
    take(app->router().setFocus(editor(caption)));
    step();
  }

  std::string editorText(std::string_view caption) {
    std::string text;

    take(app->tree().read(editor(caption), [&](const Widget &widget) {
      text = dynamic_cast<const LineEdit &>(widget).text().bytes();
    }));

    return text;
  }

  void finishLatest(std::source_location where = std::source_location::current()) {
    INFO("finishLatest caller line=" << where.line());
    REQUIRE_FALSE(executor.jobs.empty());
    REQUIRE(executor.jobs.back() != nullptr);
    executor.finish(executor.jobs.size() - 1);
    step();
    step();
  }

  std::string labelTexts() {
    std::vector<Node<Widget>> pending{layer.node()};
    std::string text;

    for (std::size_t index = 0; index < pending.size(); ++index) {
      take(app->tree().read(pending[index], [&](const Widget &widget) {
        if (const auto *label = dynamic_cast<const Label *>(&widget)) {
          text += " [" + std::string(label->text().bytes()) + "]";
        }
      }));
      const auto info = take(app->tree().inspect(pending[index]));

      pending.insert(pending.end(), info.children.begin(), info.children.end());
    }

    return text;
  }

  std::string paintedRows() {
    std::vector<Node<Widget>> pending{layer.node()};
    Node<Widget> rows;

    for (std::size_t index = 0; index < pending.size(); ++index) {
      take(app->tree().read(pending[index], [&](const Widget &widget) {
        // The list is the sole sized leaf extension beside standard controls/editors.
        if (dynamic_cast<const SizedWidget *>(&widget) && !dynamic_cast<const Layout *>(&widget) &&
            !dynamic_cast<const Control *>(&widget) && !dynamic_cast<const LineEdit *>(&widget)) {
          rows = pending[index];
        }
      }));
      const auto snapshot = take(app->tree().inspect(pending[index]));

      pending.insert(pending.end(), snapshot.children.begin(), snapshot.children.end());
    }

    REQUIRE(rows != Node<Widget>{});
    std::string cells;

    take(app->tree().frame([&] {
      class Commands final : public PaintContext {
      public:
        std::vector<RenderCommand> values;

        std::expected<void, TreeError> submit(std::span<const RenderCommand> commands) override {
          for (const auto &command : commands) {
            values.emplace_back(command);
          }

          return {};
        }
      } commands;

      take(app->tree().paint(rows, commands));
      const auto frame = take(renderFullFrame(terminal.viewport, commands.values));

      for (std::int32_t row = 0; row < terminal.viewport.height; ++row) {
        for (std::int32_t column = 0; column < terminal.viewport.width; ++column) {
          const auto cell = take(frame.at({column, row}));

          if (cell.cell.kind != CellKind::CONTINUATION) {
            cells += cell.glyph;
          }
        }

        cells += '\n';
      }
    }));

    return cells;
  }

  /** @brief Resolve one complete dialog frame while all borrowed paint text remains live.
   * @return Owning cells suitable for geometry-independent style assertions.
   */
  CellBuffer paintedDialog() {
    std::optional<CellBuffer> result;

    take(app->tree().frame([&] {
      // Mirror Application's parent-before-child paint path. WidgetTree::paint
      // paints only one widget and emits widget-local borrowed commands.
      class Commands final : public PaintContext {
      public:
        /** @brief Translate one widget's output into the enclosing synchronous surface frame.
         * @param geometry Arranged widget surface origin and inherited content clip.
         * @param decorationClip Ancestor content clip used by out-of-body shadows.
         * @param values Frame-local commands consumed before the tree borrow ends.
         */
        Commands(NodeGeometry geometry, CellRect decorationClip, std::vector<RenderCommand> &values)
            : geometry_(geometry), decorationClip_(decorationClip), values_(values) {
        }

        /** @brief Retain paint commands only for the enclosing synchronous frame.
         * @param commands Borrowed widget output, valid through this frame.
         * @return Success or INVALID_GEOMETRY for an overflowing surface transform.
         */
        std::expected<void, TreeError> submit(std::span<const RenderCommand> commands) override {
          for (const auto &command : commands) {
            auto transformed = std::visit(
              [&](const auto &value) -> std::expected<void, TreeError> {
                const auto clip = value.clip.translated(geometry_.surface.origin());

                if (!clip)
                  return std::unexpected(TreeError::INVALID_GEOMETRY);

                auto surface = value;

                if constexpr (std::same_as<std::decay_t<decltype(value)>, TextCommand>) {
                  const auto origin = translated(value.origin, geometry_.surface.origin());

                  if (!origin)
                    return std::unexpected(TreeError::INVALID_GEOMETRY);

                  surface.origin = *origin;
                  surface.clip = clip->intersection(geometry_.clip);
                } else {
                  const auto area = value.area.translated(geometry_.surface.origin());

                  if (!area)
                    return std::unexpected(TreeError::INVALID_GEOMETRY);

                  surface.area = *area;

                  if constexpr (std::same_as<std::decay_t<decltype(value)>, FillCommand>) {
                    surface.clip = clip->intersection(geometry_.clip);
                  } else {
                    const auto occluder = value.occluder.translated(geometry_.surface.origin());

                    if (!occluder)
                      return std::unexpected(TreeError::INVALID_GEOMETRY);

                    surface.clip = clip->intersection(decorationClip_);
                    surface.occluder = *occluder;
                  }
                }

                // TextCommand borrows text and is constructible, not assignable.
                values_.emplace_back(surface);

                return {};
              },
              command);

            if (!transformed)
              return transformed;
          }

          return {};
        }

      private:
        NodeGeometry geometry_;
        CellRect decorationClip_;
        std::vector<RenderCommand> &values_;
      };

      std::vector<RenderCommand> commands;
      const auto paint = [&](auto &&self, Node<Widget> node) -> void {
        const auto snapshot = take(app->tree().inspect(node));

        if (!snapshot.visible || !snapshot.geometry.valid)
          return;

        Commands sink(snapshot.geometry, snapshot.decorationClip.value_or(snapshot.geometry.clip), commands);

        take(app->tree().paint(node, sink));

        for (const auto child : snapshot.children)
          self(self, child);
      };

      paint(paint, layer.node());
      result = take(renderFullFrame(terminal.viewport, commands));
    }));

    return std::move(*result);
  }

  bool hasLabel(std::string_view text) {
    std::vector<Node<Widget>> pending{layer.node()};

    for (std::size_t index = 0; index < pending.size(); ++index) {
      bool matches{};

      take(app->tree().read(pending[index], [&](const Widget &widget) {
        const auto *label = dynamic_cast<const Label *>(&widget);

        matches = label && label->text().bytes().find(text) != std::string::npos;
      }));

      if (matches) {
        return true;
      }

      const auto info = take(app->tree().inspect(pending[index]));

      pending.insert(pending.end(), info.children.begin(), info.children.end());
    }

    return false;
  }
};

#ifdef _WIN32
constexpr std::string_view LOCATION_BUTTON = "Drives";
#else
constexpr std::string_view LOCATION_BUTTON = "Root";
#endif
} // namespace

TEST_CASE("cold dialog is inactive and cancellation returns focus without a selection") {
  Fixture fixture;

  CHECK(fixture.executor.jobs.empty());
  CHECK_FALSE(fixture.chooser.opened());
  fixture.load();
  CHECK(fixture.chooser.opened());
  CHECK(fixture.results.empty());
  CHECK(take(fixture.app->router().focused()) != fixture.opener.node());
  fixture.key(InputKey::ESCAPE);
  CHECK_FALSE(fixture.chooser.opened());
  REQUIRE(fixture.results.size() == 1);
  CHECK_FALSE(fixture.results[0].path);
  CHECK(take(fixture.app->router().focused()) == fixture.opener.node());
  take(fixture.chooser.cancel());
  CHECK(fixture.results.size() == 1);

  const auto jobs = fixture.executor.jobs.size();

  fixture.step();
  fixture.step();
  CHECK(fixture.executor.jobs.size() == jobs);
}

TEST_CASE("Escape from dirty Find and Name closes once and cancels pending metadata") {
  for (const auto caption : {"Find", "Name"}) {
    INFO("editor=" << caption);

    Fixture fixture;

    take(fixture.chooser.open());
    REQUIRE(fixture.executor.jobs.size() == 1);
    const auto pending = fixture.executor.jobs.front();

    REQUIRE_FALSE(pending->stopToken().stop_requested());
    fixture.focusEditor(caption);
    fixture.input(KeyEvent{InputKey::CHARACTER, U'a', {.control = true}, KeyAction::PRESS});
    fixture.input(PasteInputEvent{"unsubmitted draft"});
    REQUIRE(fixture.editorText(caption) == "unsubmitted draft");
    fixture.key(InputKey::ESCAPE);
    CHECK_FALSE(fixture.chooser.opened());
    CHECK_FALSE(take(fixture.layer.opened()));
    REQUIRE(fixture.results.size() == 1);
    CHECK_FALSE(fixture.results.front().path);
    CHECK(pending->stopToken().stop_requested());
    CHECK(take(fixture.app->router().focused()) == fixture.opener.node());
    fixture.finishLatest(); // A cancelled generation cannot deliver a second result.
    CHECK(fixture.results.size() == 1);
    take(fixture.chooser.cancel());
    CHECK(fixture.results.size() == 1);
  }
}

TEST_CASE("typed file selection is asynchronous and cancellation/reopen drops earlier completion") {
  Fixture fixture;

  take(fixture.chooser.open(fixture.root / "book.pdf"));
  CHECK(fixture.results.empty());
  fixture.executor.finish(0);
  take(fixture.chooser.cancel());
  take(fixture.chooser.open(fixture.root / "empty"));
  fixture.step();
  REQUIRE(fixture.results.size() == 1);
  CHECK_FALSE(fixture.results[0].path);
  CHECK(fixture.chooser.opened());
  fixture.executor.finish(1);
  fixture.step();
  CHECK(fixture.results.size() == 1);
  take(fixture.chooser.cancel());

  take(fixture.chooser.open(fixture.root / "book.pdf"));
  fixture.executor.finish(2);
  fixture.step();
  REQUIRE(fixture.results.size() == 3);
  REQUIRE(fixture.results.back().path);
  CHECK(*fixture.results.back().path == fixture.root / "book.pdf");
  CHECK_FALSE(fixture.chooser.opened());
}

TEST_CASE("pending initial listing preserves a newer unsubmitted pathbar draft") {
  Fixture fixture;

  take(fixture.chooser.open());
  REQUIRE(fixture.executor.jobs.size() == 1);
  const auto pathbar = fixture.editor("Path");
  take(fixture.app->router().setFocus(pathbar));
  const auto draft = fileDialogDisplayPath(fixture.root / "unsubmitted.pdf");

  fixture.input(KeyEvent{InputKey::CHARACTER, U'a', {.control = true}, KeyAction::PRESS});
  fixture.input(PasteInputEvent{draft});
  fixture.step();
  std::string beforeCompletion;

  take(fixture.app->tree().read(pathbar, [&](const Widget &widget) {
    if (const auto *editor = dynamic_cast<const LineEdit *>(&widget)) {
      beforeCompletion = editor->text().bytes();
    }
  }));
  REQUIRE(beforeCompletion == draft);
  CHECK(fixture.executor.jobs.size() == 1); // No Enter and no new request.
  fixture.executor.finish(0);
  fixture.step();
  std::string afterCompletion;

  take(fixture.app->tree().read(pathbar, [&](const Widget &widget) {
    if (const auto *editor = dynamic_cast<const LineEdit *>(&widget)) {
      afterCompletion = editor->text().bytes();
    }
  }));
  CHECK(afterCompletion == draft);
  CHECK(fixture.results.empty());
  CHECK(fixture.chooser.opened());
}

TEST_CASE("unchanged pathbar still adopts initial and Parent directory displays") {
  Fixture fixture;

  take(fixture.chooser.open(fixture.root / "empty"));
  const auto pathbar = fixture.editor("Path");

  fixture.executor.finish(0);
  fixture.step();
  std::string initialDisplay;

  take(fixture.app->tree().read(pathbar, [&](const Widget &widget) {
    if (const auto *editor = dynamic_cast<const LineEdit *>(&widget)) {
      initialDisplay = editor->text().bytes();
    }
  }));
  CHECK(initialDisplay == fileDialogDisplayPath(fixture.root / "empty"));
  fixture.clickButton("Up"); // Request the owned fixture parent.
  REQUIRE(fixture.executor.jobs.size() == 2);
  fixture.executor.finish(1);
  fixture.step();
  std::string parentDisplay;

  take(fixture.app->tree().read(pathbar, [&](const Widget &widget) {
    if (const auto *editor = dynamic_cast<const LineEdit *>(&widget)) {
      parentDisplay = editor->text().bytes();
    }
  }));
  CHECK(parentDisplay == fileDialogDisplayPath(fixture.root));
  CHECK(fixture.results.empty());
  CHECK(fixture.chooser.opened());
}

TEST_CASE("typed path enters the same worker chooser and missing paths remain recoverable") {
  Fixture fixture;

  fixture.load();
  fixture.focusEditor("Path");
  fixture.type(fileDialogDisplayPath(fixture.root / "missing"));
  REQUIRE(fixture.executor.jobs.size() == 2);
  fixture.executor.finish(1);
  fixture.step();
  CHECK(fixture.chooser.opened());
  CHECK(fixture.results.empty());
  fixture.type(fileDialogDisplayPath(fixture.root / "book.pdf"));
  REQUIRE(fixture.executor.jobs.size() == 3);
  fixture.executor.finish(2);
  fixture.step();
  REQUIRE(fixture.results.size() == 1);
  REQUIRE(fixture.results.front().path);
  CHECK(*fixture.results.front().path == fixture.root / "book.pdf");
}

TEST_CASE("directory selection uses listing keyboard identity and validates the required type") {
  Fixture fixture(FileDialogMode::SELECT_DIRECTORY);

  fixture.load();
  fixture.focusRows();
  fixture.key(InputKey::ENTER); // Navigate the rendered directory, never select by a new index.
  REQUIRE(fixture.executor.jobs.size() == 2);
  fixture.executor.finish(1);
  fixture.step();
  CHECK(fixture.results.empty());
  CHECK(fixture.chooser.opened());
  fixture.clickButton("Select folder");
  REQUIRE(fixture.executor.jobs.size() == 3);
  fixture.executor.finish(2);
  fixture.step();
  REQUIRE(fixture.results.size() == 1);
  REQUIRE(fixture.results.front().path);
  CHECK(*fixture.results.front().path == fixture.root / "empty");
}

TEST_CASE("directory footer can choose current folder despite an automatically selected child") {
  Fixture fixture(FileDialogMode::SELECT_DIRECTORY);

  take(fixture.chooser.open(fixture.root / "empty"));
  fixture.executor.finish(0);
  fixture.step();
  fixture.clickButton("Up"); // Navigate back to the nonempty parent.
  REQUIRE(fixture.executor.jobs.size() == 2);
  fixture.executor.finish(1);
  fixture.step();
  fixture.clickButton("Current folder");
  REQUIRE(fixture.executor.jobs.size() == 3);
  CHECK(fixture.results.empty());
  fixture.executor.finish(2);
  fixture.step();
  REQUIRE(fixture.results.size() == 1);
  REQUIRE(fixture.results.front().path);
  CHECK(*fixture.results.front().path == fixture.root);
}

TEST_CASE("folder mode omits irrelevant file types and keeps its native selection actions visible") {
  Fixture fixture(FileDialogMode::SELECT_DIRECTORY, false, 2048, {".pdf"});

  fixture.resize({48, 18});
  fixture.load();
  CHECK_FALSE(fixture.visible(fixture.button("File types: Supported", false)));

  for (const auto caption : {"Current folder", "Select folder", "Cancel"}) {
    const auto geometry = take(fixture.app->tree().inspect(fixture.button(caption))).geometry;

    CHECK(geometry.valid);
    CHECK(geometry.surface.size().height == 1);
    CHECK(geometry.clip.contains(geometry.surface));
  }

  fixture.key(InputKey::ENTER); // A listed native directory remains navigable with an irrelevant suffix policy.
  fixture.finishLatest();
  CHECK(fixture.hasLabel("No matching items"));
  CHECK_FALSE(fixture.hasLabel("Enter"));
  CHECK_FALSE(fixture.hasLabel("Esc"));
  fixture.clickButton("Current folder");
  fixture.finishLatest();
  REQUIRE(fixture.results.size() == 1);
  REQUIRE(fixture.results.back().path);
  CHECK(*fixture.results.back().path == fixture.root / "empty");
}

TEST_CASE("directory Select still chooses the selected child instead of current folder") {
  Fixture fixture(FileDialogMode::SELECT_DIRECTORY);

  fixture.load();
  fixture.focusRows();
  fixture.clickButton("Select folder");
  REQUIRE(fixture.executor.jobs.size() == 2);
  CHECK(fixture.results.empty());
  fixture.executor.finish(1);
  fixture.step();
  REQUIRE(fixture.results.size() == 1);
  REQUIRE(fixture.results.front().path);
  CHECK(*fixture.results.front().path == fixture.root / "empty");
}

TEST_CASE("Current folder ignores a pending navigation instead of selecting the older directory") {
  Fixture fixture(FileDialogMode::SELECT_DIRECTORY);

  fixture.load();
  fixture.focusEditor("Path");
  fixture.type(fileDialogDisplayPath(fixture.root / "empty"));
  REQUIRE(fixture.executor.jobs.size() == 2);
  const auto currentFolder = fixture.button("Current folder");

  CHECK_FALSE(take(fixture.app->tree().inspect(currentFolder)).enabled);
  CHECK(fixture.executor.jobs.size() == 2);
  CHECK(fixture.results.empty());
  CHECK(fixture.chooser.opened());
  fixture.executor.finish(1);
  fixture.step();
  CHECK(take(fixture.app->tree().inspect(currentFolder)).enabled);
  fixture.clickButton("Current folder");
  REQUIRE(fixture.executor.jobs.size() == 3);
  fixture.executor.finish(2);
  fixture.step();
  REQUIRE(fixture.results.size() == 1);
  REQUIRE(fixture.results.front().path);
  CHECK(*fixture.results.front().path == fixture.root / "empty");
}

TEST_CASE("location navigation has no current folder and retains newer typed drafts") {
  Fixture fixture(FileDialogMode::SELECT_DIRECTORY);

  fixture.load();
  const auto pathbar = fixture.editor("Path");

  fixture.clickButton(LOCATION_BUTTON);
  REQUIRE(fixture.executor.jobs.size() == 2);
  take(fixture.app->router().setFocus(pathbar));
  const auto draft = fileDialogDisplayPath(fixture.root / "unsubmitted");

  fixture.input(KeyEvent{InputKey::CHARACTER, U'a', {.control = true}, KeyAction::PRESS});
  fixture.input(PasteInputEvent{draft});
  fixture.executor.finish(1);
  fixture.step();
  std::string displayed;

  take(fixture.app->tree().read(pathbar, [&](const Widget &widget) {
    displayed = dynamic_cast<const LineEdit &>(widget).text().bytes();
  }));
  CHECK(displayed == draft);
  CHECK_FALSE(take(fixture.app->tree().inspect(fixture.button("Current folder"))).enabled);
  CHECK(fixture.results.empty());
  fixture.clickButton("Up"); // A virtual list has no filesystem parent to select.
  CHECK(fixture.executor.jobs.size() == 2);
  fixture.key(InputKey::ESCAPE);
  REQUIRE(fixture.results.size() == 1);
  CHECK_FALSE(fixture.results.front().path);
}

TEST_CASE("Parent at a filesystem root enters locations and Open navigates its selected drive") {
  Fixture fixture;

  take(fixture.chooser.open(fixture.root.root_path()));
  const auto pathbar = fixture.editor("Path");

  fixture.executor.finish(0);
  fixture.step();
  fixture.clickButton("Up");
  REQUIRE(fixture.executor.jobs.size() == 2);
  fixture.executor.finish(1);
  fixture.step();
  const auto locations = take(readFileDialogLocations({}, 1));
  std::size_t index{};

  while (index < locations->entries.size() && locations->entries[index].path != fixture.root.root_path()) {
    ++index;
  }

  REQUIRE(index < locations->entries.size());
  fixture.clickButton(LOCATION_BUTTON); // Explicit command offers the same virtual view.
  fixture.executor.finish(2);
  fixture.step();
  fixture.focusRows();

  for (std::size_t offset = 0; offset < index; ++offset) {
    fixture.key(InputKey::DOWN);
  }

  fixture.clickButton("Open"); // Open-file mode navigates a root instead of validating it as a file.
  REQUIRE(fixture.executor.jobs.size() == 4);
  fixture.executor.finish(3);
  fixture.step();
  std::string displayed;

  take(fixture.app->tree().read(pathbar, [&](const Widget &widget) {
    displayed = dynamic_cast<const LineEdit &>(widget).text().bytes();
  }));
  CHECK(displayed == fileDialogDisplayPath(fixture.root.root_path()));
  CHECK(fixture.chooser.opened());
  CHECK(fixture.results.empty());
}

TEST_CASE("directory mode Select validates the highlighted filesystem root") {
  Fixture fixture(FileDialogMode::SELECT_DIRECTORY);

  fixture.load();
  fixture.clickButton(LOCATION_BUTTON);
  fixture.executor.finish(1);
  fixture.step();
  const auto locations = take(readFileDialogLocations({}, 1));
  std::size_t index{};

  while (index < locations->entries.size() && locations->entries[index].path != fixture.root.root_path()) {
    ++index;
  }

  REQUIRE(index < locations->entries.size());
  fixture.focusRows();

  for (std::size_t offset = 0; offset < index; ++offset) {
    fixture.key(InputKey::DOWN);
  }

  CHECK_FALSE(take(fixture.app->tree().inspect(fixture.button("Current folder"))).enabled);
  fixture.clickButton("Select folder");
  REQUIRE(fixture.executor.jobs.size() == 3);
  CHECK(fixture.results.empty());
  fixture.executor.finish(2);
  fixture.step();
  REQUIRE(fixture.results.size() == 1);
  REQUIRE(fixture.results.front().path);
  CHECK(*fixture.results.front().path == fixture.root.root_path());
}

TEST_CASE("executor backpressure is recoverable and layer removal cancels without a result") {
  Fixture fixture;

  fixture.executor.reject = true;
  take(fixture.chooser.open());
  CHECK(fixture.chooser.opened());
  CHECK(fixture.executor.jobs.empty());
  CHECK(fixture.results.empty());

  fixture.executor.reject = false;
  take(fixture.chooser.open());
  REQUIRE(fixture.executor.jobs.size() == 1);
  fixture.executor.finish(0);
  take(fixture.scene->remove(fixture.layer.node()));
  fixture.step();
  CHECK(fixture.results.empty());
  CHECK_FALSE(fixture.chooser.opened());
  CHECK_FALSE(fixture.chooser.open());
}

TEST_CASE("PathPicker exposes a root mounted layer rather than a clipped nested modal") {
  std::filesystem::path selected;
  auto picker = ui::pathPicker(std::filesystem::path("."), {.initialDirectory = "."}, [&](std::filesystem::path value) {
    selected = std::move(value);
  });

  static_assert(std::same_as<decltype(picker.field), ui::Description<Row>>);
  static_assert(std::same_as<decltype(picker.layer), ui::Description<Dialog>>);
  auto app = take(Application::create());
  auto scene = take(ManagedScene::create(*app));
  const auto mounted =
    ui::mount(*scene, ui::overlayHost(ui::vbox(ui::label("Folder"), std::move(picker.field)), std::move(picker.layer)));

  CHECK(mounted);
  CHECK(scene->requiresBackgroundExecutor());
  CHECK(selected.empty());
}

TEST_CASE("PathPicker Browse lists the file parent while Enter still accepts the literal file") {
  Fixture fixture(FileDialogMode::OPEN_FILE, true);

  const auto field = take(fixture.app->router().focused());

  CHECK(fixture.executor.jobs.empty());
  fixture.key(InputKey::TAB); // Browse.
  bool browseFocused{};

  take(fixture.app->tree().read(take(fixture.app->router().focused()), [&](const Widget &widget) {
    const auto *button = dynamic_cast<const Button *>(&widget);

    browseFocused = button && button->text().bytes() == "Browse";
  }));
  REQUIRE(browseFocused);
  fixture.key(InputKey::ENTER); // Browse must list the parent, not accept the existing file.
  REQUIRE(fixture.executor.jobs.size() == 1);
  fixture.executor.finish(0);
  fixture.step();
  REQUIRE(fixture.results.empty());
  CHECK(take(fixture.layer.opened()));
  CHECK(fixture.editorText("Path") == fileDialogDisplayPath(fixture.root));
  fixture.key(InputKey::ESCAPE);
  CHECK_FALSE(take(fixture.layer.opened()));
  CHECK(fixture.results.empty());
  fixture.input(KeyEvent{InputKey::TAB, {}, {.shift = true}, KeyAction::PRESS});
  fixture.step();
  CHECK(take(fixture.app->router().focused()) == field);
  fixture.key(InputKey::ENTER); // The unchanged field still validates the literal existing file.
  REQUIRE(fixture.executor.jobs.size() == 2);
  fixture.executor.finish(1);
  fixture.step();
  REQUIRE(fixture.results.size() == 1);
  REQUIRE(fixture.results.front().path);
  CHECK(*fixture.results.front().path == fixture.root / "book.pdf");
  CHECK_FALSE(take(fixture.layer.opened()));
}

TEST_CASE("directory PathPicker Browse and Current folder select the exact field directory") {
  Fixture fixture(FileDialogMode::SELECT_DIRECTORY, true);

  CHECK(fixture.executor.jobs.empty());
  fixture.key(InputKey::TAB);   // Browse.
  fixture.key(InputKey::ENTER); // Directory mode retains the directory itself.
  REQUIRE(fixture.executor.jobs.size() == 1);
  fixture.executor.finish(0);
  fixture.step();
  REQUIRE(fixture.results.empty());
  CHECK(take(fixture.layer.opened()));
  CHECK(fixture.editorText("Path") == fileDialogDisplayPath(fixture.root));
  fixture.clickButton("Current folder");
  REQUIRE(fixture.executor.jobs.size() == 2);
  fixture.executor.finish(1);
  fixture.step();
  REQUIRE(fixture.results.size() == 1);
  REQUIRE(fixture.results.front().path);
  CHECK(*fixture.results.front().path == fixture.root);
  CHECK_FALSE(take(fixture.layer.opened()));
}

TEST_CASE("selection dismissal allocation failure preserves modal controller consistency and recovery") {
  unsigned failuresWhileOpen{};
  unsigned failuresAfterClose{};
  constexpr std::ptrdiff_t MAX_FAILURE_POINT = 128;

  for (std::ptrdiff_t point = 0; point < MAX_FAILURE_POINT; ++point) {
    Fixture fixture;

    take(fixture.chooser.open(fixture.root / "book.pdf"));
    fixture.executor.finish(0);
    allocationFailure::hits = 0;
    allocationFailure::remaining = point;
    auto dispatched = fixture.app->scheduler().dispatch();
    allocationFailure::remaining = -1;
    const auto hit = allocationFailure::hits;
    const auto actual = take(fixture.layer.opened());

    REQUIRE(dispatched);
    CHECK(fixture.chooser.opened() == actual);

    if (!hit) {
      break;
    }

    if (actual) {
      ++failuresWhileOpen;
      CHECK(fixture.results.empty());
      take(fixture.chooser.cancel());
      REQUIRE(fixture.results.size() == 1);
      CHECK_FALSE(fixture.results.front().path);
      take(fixture.chooser.open(fixture.root / "book.pdf"));
      fixture.executor.finish(1);
      take(fixture.app->scheduler().dispatch());
      REQUIRE(fixture.results.size() == 2);
      CHECK(fixture.results.back().path.has_value());
    } else {
      ++failuresAfterClose;
      CHECK_FALSE(fixture.chooser.opened());
    }
  }

  CHECK(failuresWhileOpen > 0);
  INFO("allocation failures while modal open=" << failuresWhileOpen << ", after close=" << failuresAfterClose);
}

TEST_CASE("paged directory navigation restores its page and selected native child") {
  Fixture fixture(FileDialogMode::OPEN_FILE, false, 2);

  for (const auto name : {"alpha", "omega", "zeta"}) {
    REQUIRE(std::filesystem::create_directory(fixture.root / name));
  }

  fixture.load();
  fixture.clickButton("Next");
  fixture.finishLatest();
  REQUIRE(fixture.hasLabel("Page 2"));
  fixture.key(InputKey::ENTER); // Navigation completion focused the first row: omega.
  fixture.finishLatest();
  CHECK(fixture.editorText("Path") == fileDialogDisplayPath(fixture.root / "omega"));
  fixture.clickButton("Up");
  fixture.finishLatest();
  CHECK(fixture.editorText("Path") == fileDialogDisplayPath(fixture.root));
  CHECK(fixture.hasLabel("Page 2"));
  fixture.key(InputKey::ENTER); // Up restored omega rather than resetting to alpha.
  fixture.finishLatest();
  CHECK(fixture.editorText("Path") == fileDialogDisplayPath(fixture.root / "omega"));
  fixture.clickButton("Back");
  fixture.finishLatest();
  CHECK(fixture.hasLabel("Page 2"));
  fixture.key(InputKey::DOWN);
  fixture.key(InputKey::ENTER);
  fixture.finishLatest();
  CHECK(fixture.editorText("Path") == fileDialogDisplayPath(fixture.root / "zeta"));
  CHECK(fixture.results.empty());
}

TEST_CASE("whole-folder filter and bounded pages expose matches beyond the first page") {
  Fixture fixture(FileDialogMode::OPEN_FILE, false, 2);

  for (int index = 0; index < 5; ++index) {
    std::ofstream(fixture.root / ("item-" + std::to_string(index) + ".pdf")) << "original fixture";
  }

  fixture.load();
  fixture.focusEditor("Find");
  fixture.type("item-");
  fixture.finishLatest();
  const auto filteredFocus = take(fixture.app->router().focused());
  const auto filteredGeometry = take(fixture.app->tree().inspect(filteredFocus)).geometry;

  INFO("filtered labels=" << fixture.labelTexts());
  INFO("filtered focus geometry=" << filteredGeometry.surface.size().width << "x"
                                  << filteredGeometry.surface.size().height);
  CHECK(fixture.hasLabel("Page 1 | 1-2 / 2+"));
  fixture.clickButton("Next");
  fixture.finishLatest();
  CHECK(fixture.hasLabel("Page 2"));
  fixture.clickButton("Next");
  fixture.finishLatest();
  CHECK(fixture.hasLabel("Page 3 | 1-1 / 1"));
  CHECK_FALSE(take(fixture.app->tree().inspect(fixture.button("Next"))).enabled);
  fixture.clickButton("Previous");
  fixture.finishLatest();
  CHECK(fixture.hasLabel("Page 2"));
  fixture.clickButton("First");
  fixture.finishLatest();
  CHECK(fixture.hasLabel("Page 1"));
  CHECK_FALSE(take(fixture.app->tree().inspect(fixture.button("Previous"))).enabled);
  fixture.clickButton("Clear");
  fixture.finishLatest();
  CHECK(fixture.editorText("Find").empty());
  fixture.focusEditor("Find");
  fixture.type("item-4"); // This file belonged to the last unfiltered page.
  fixture.finishLatest();
  fixture.key(InputKey::ENTER);
  fixture.finishLatest();
  REQUIRE(fixture.results.size() == 1);
  REQUIRE(fixture.results.front().path);
  CHECK(*fixture.results.front().path == fixture.root / "item-4.pdf");
}

TEST_CASE("Open enters a highlighted folder and modified navigation remains modal-scoped") {
  Fixture fixture;

  fixture.load();
  fixture.focusRows();
  fixture.clickButton("Open");
  fixture.finishLatest();
  CHECK(fixture.editorText("Path") == fileDialogDisplayPath(fixture.root / "empty"));
  CHECK(fixture.results.empty());
  fixture.input(KeyEvent{InputKey::UP, {}, {.alt = true}, KeyAction::PRESS});
  fixture.step();
  fixture.finishLatest();
  CHECK(fixture.editorText("Path") == fileDialogDisplayPath(fixture.root));
  fixture.input(KeyEvent{InputKey::LEFT, {}, {.alt = true}, KeyAction::PRESS});
  fixture.step();
  fixture.finishLatest();
  CHECK(fixture.editorText("Path") == fileDialogDisplayPath(fixture.root / "empty"));
  fixture.key(InputKey::ESCAPE);
  const auto jobs = fixture.executor.jobs.size();

  fixture.input(KeyEvent{InputKey::UP, {}, {.alt = true}, KeyAction::PRESS});
  fixture.step();
  CHECK(fixture.executor.jobs.size() == jobs);
}

TEST_CASE("navigation completion preserves a newer path draft and its focus") {
  Fixture fixture;

  take(fixture.chooser.open(fixture.root / "empty"));
  fixture.finishLatest();
  fixture.clickButton("Up");
  fixture.focusEditor("Path");
  fixture.input(KeyEvent{InputKey::CHARACTER, U'a', {.control = true}, KeyAction::PRESS});
  fixture.input(PasteInputEvent{"newer unsubmitted native path"});
  const auto focused = take(fixture.app->router().focused());

  fixture.finishLatest();
  CHECK(fixture.editorText("Path") == "newer unsubmitted native path");
  CHECK(take(fixture.app->router().focused()) == focused);
  CHECK(fixture.results.empty());
}

TEST_CASE("filter completion preserves a newer draft in the same editor") {
  Fixture fixture;

  std::ofstream(fixture.root / "initial-match.pdf") << "original fixture";
  std::ofstream(fixture.root / "newer-target.pdf") << "original fixture";
  fixture.load();
  fixture.focusEditor("Find");
  fixture.type("initial");
  fixture.input(KeyEvent{InputKey::CHARACTER, U'a', {.control = true}, KeyAction::PRESS});
  fixture.input(PasteInputEvent{"newer"});
  const auto focused = take(fixture.app->router().focused());

  fixture.finishLatest();
  CHECK(fixture.editorText("Find") == "newer");
  CHECK(take(fixture.app->router().focused()) == focused);
  const auto jobs = fixture.executor.jobs.size();

  fixture.key(InputKey::ENTER); // Submit the newer filter instead of activating the old result.
  REQUIRE(fixture.executor.jobs.size() == jobs + 1);
  fixture.finishLatest();
  CHECK(fixture.results.empty());
  fixture.key(InputKey::ENTER); // The unchanged draft now returns focus to its new result.
  fixture.finishLatest();
  REQUIRE(fixture.results.size() == 1);
  REQUIRE(fixture.results.front().path);
  CHECK(*fixture.results.front().path == fixture.root / "newer-target.pdf");
}

TEST_CASE("Up into an unvisited parent retains All files policy") {
  Fixture fixture(FileDialogMode::OPEN_FILE, false, 2048, {".pdf"});
  const auto extra = fixture.root / "visible-only-in-all.txt";

  std::ofstream(extra) << "original fixture";
  take(fixture.chooser.open(fixture.root / "empty"));
  fixture.finishLatest();
  fixture.clickButton("File types: Supported");
  fixture.finishLatest();
  fixture.clickButton("Up");
  fixture.finishLatest();
  CHECK(fixture.hasLabel("3 items")); // empty/, book.pdf and the otherwise excluded TXT.
  fixture.focusEditor("Find");
  fixture.type("visible-only-in-all");
  fixture.finishLatest();
  fixture.key(InputKey::ENTER);
  fixture.finishLatest();
  REQUIRE(fixture.results.size() == 1);
  REQUIRE(fixture.results.front().path);
  CHECK(*fixture.results.front().path == extra);
}

TEST_CASE("allocation failure after page admission keeps the new query coherent") {
  Fixture fixture(FileDialogMode::OPEN_FILE, false, 2);
  const std::string prefix = "allocation-navigation-item-with-owned-query-";

  for (int index = 0; index < 5; ++index) {
    std::ofstream(fixture.root / (prefix + std::to_string(index) + ".pdf")) << "original fixture";
  }

  fixture.load();
  fixture.focusEditor("Find");
  fixture.type(prefix);
  fixture.finishLatest();
  REQUIRE(fixture.hasLabel("Page 1"));
  take(fixture.app->router().setFocus(fixture.button("Next")));
  const auto jobs = fixture.executor.jobs.size();

  allocationFailure::hits = 0;
  fixture.executor.failAfterSubmit = true;
  fixture.key(InputKey::ENTER);
  allocationFailure::remaining = -1;
  REQUIRE(allocationFailure::hits == 1);
  REQUIRE(fixture.executor.jobs.size() == jobs + 1);
  fixture.finishLatest();
  CHECK(fixture.chooser.opened());
  CHECK(fixture.results.empty());
  CHECK(fixture.editorText("Path") == fileDialogDisplayPath(fixture.root));
  CHECK(fixture.editorText("Find") == prefix);
  CHECK(fixture.hasLabel("Page 2"));
  fixture.key(InputKey::ESCAPE);
  REQUIRE(fixture.results.size() == 1);
  CHECK_FALSE(fixture.results.front().path);
}

TEST_CASE("pending page navigation does not replace newer filter focus") {
  Fixture fixture(FileDialogMode::OPEN_FILE, false, 2);

  for (int index = 0; index < 5; ++index) {
    std::ofstream(fixture.root / ("item-" + std::to_string(index) + ".pdf")) << "original fixture";
  }

  fixture.load();
  fixture.focusEditor("Find");
  fixture.type("item-");
  fixture.finishLatest();
  fixture.clickButton("Next");
  CHECK(take(fixture.app->tree().inspect(fixture.button("Next"))).enabled);
  fixture.focusEditor("Find");
  fixture.input(KeyEvent{InputKey::CHARACTER, U'a', {.control = true}, KeyAction::PRESS});
  fixture.input(PasteInputEvent{"item-4"});
  const auto focused = take(fixture.app->router().focused());

  fixture.finishLatest();
  CHECK(fixture.editorText("Find") == "item-4");
  CHECK(take(fixture.app->router().focused()) == focused);
  fixture.key(InputKey::ENTER);
  fixture.finishLatest();
  fixture.key(InputKey::ENTER);
  fixture.finishLatest();
  REQUIRE(fixture.results.size() == 1);
  REQUIRE(fixture.results.front().path);
  CHECK(*fixture.results.front().path == fixture.root / "item-4.pdf");
}

TEST_CASE("checkpoint survives scene retirement with page selection drafts and focus") {
  Fixture original(FileDialogMode::OPEN_FILE, false, 2);

  for (int index = 0; index < 5; ++index) {
    std::ofstream(original.root / ("item-" + std::to_string(index) + ".pdf")) << "original fixture";
  }

  original.load();
  original.focusEditor("Find");
  original.type("item-");
  original.finishLatest();
  original.clickButton("Next");
  original.finishLatest();
  original.key(InputKey::DOWN); // Preserve the second native file on page 2.
  original.focusEditor("Path");
  original.input(KeyEvent{InputKey::CHARACTER, U'a', {.control = true}, KeyAction::PRESS});
  original.input(PasteInputEvent{"unsubmitted path draft"});
  original.focusEditor("Find");
  original.input(KeyEvent{InputKey::CHARACTER, U'a', {.control = true}, KeyAction::PRESS});
  original.input(PasteInputEvent{"item-4"});
  const auto checkpoint = take(original.chooser.checkpoint());

  original.retireScene();
  CHECK(original.results.empty());
  expectError(original.chooser.checkpoint(), TreeError::CLOSED);
  Fixture resumed(FileDialogMode::OPEN_FILE, false, 2);

  take(resumed.chooser.resume(checkpoint));
  resumed.finishLatest();
  CHECK(resumed.hasLabel("Page 2"));
  CHECK(resumed.editorText("Path") == "unsubmitted path draft");
  CHECK(resumed.editorText("Find") == "item-4");
  CHECK(take(resumed.app->router().focused()) == resumed.editor("Find"));
  resumed.focusRows();
  resumed.key(InputKey::ENTER);
  resumed.finishLatest();
  REQUIRE(resumed.results.size() == 1);
  REQUIRE(resumed.results.back().path);
  CHECK(*resumed.results.back().path == original.root / "item-3.pdf");

  // Reusing the immutable value restores the applied page query and its newer
  // unsubmitted filter separately. Enter in Find submits that newer query.
  take(resumed.chooser.resume(checkpoint));
  resumed.finishLatest();
  resumed.key(InputKey::ENTER);
  resumed.finishLatest();
  CHECK(resumed.hasLabel("1 item"));
  resumed.key(InputKey::ENTER);
  resumed.finishLatest();
  REQUIRE(resumed.results.size() == 2);
  REQUIRE(resumed.results.back().path);
  CHECK(*resumed.results.back().path == original.root / "item-4.pdf");
}

TEST_CASE("checkpoint retains pending page intent across successive retired scenes") {
  Fixture original(FileDialogMode::OPEN_FILE, false, 2);

  for (const auto name : {"alpha", "omega", "zeta"}) {
    REQUIRE(std::filesystem::create_directory(original.root / name));
  }

  original.load();
  original.clickButton("Next"); // Accepted page 2; its worker has not completed.
  const auto pendingJob = original.executor.jobs.size() - 1;
  const auto checkpoint = take(original.chooser.checkpoint());

  original.retireScene();
  CHECK(original.results.empty());
  Fixture second(FileDialogMode::OPEN_FILE, false, 2);

  take(second.chooser.resume(checkpoint));
  const auto secondJob = second.executor.jobs.size() - 1;
  const auto continued = take(second.chooser.checkpoint());

  second.retireScene();
  CHECK(second.results.empty());
  original.executor.finish(pendingJob);
  second.executor.finish(secondJob);
  Fixture third(FileDialogMode::OPEN_FILE, false, 2);

  take(third.chooser.resume(continued));
  third.finishLatest();
  CHECK(third.hasLabel("Page 2"));
  third.key(InputKey::ENTER); // Pending navigation intended list focus, not the disabled Next control.
  third.finishLatest();
  CHECK(third.editorText("Path") == fileDialogDisplayPath(original.root / "omega"));
  CHECK(third.results.empty());
  third.key(InputKey::ESCAPE);
  REQUIRE(third.results.size() == 1);
  CHECK_FALSE(third.results.back().path);
}

TEST_CASE("checkpoint preserves Cancel focus instead of converting Enter into Open") {
  Fixture original;

  original.load();
  take(original.app->router().setFocus(original.button("Cancel")));
  original.step();
  const auto checkpoint = take(original.chooser.checkpoint());

  original.retireScene();
  CHECK(original.results.empty());
  Fixture resumed;

  take(resumed.chooser.resume(checkpoint));
  CHECK(take(resumed.app->router().focused()) == resumed.button("Cancel"));
  resumed.finishLatest();
  CHECK(take(resumed.app->router().focused()) == resumed.button("Cancel"));
  resumed.key(InputKey::ENTER);
  REQUIRE(resumed.results.size() == 1);
  CHECK_FALSE(resumed.results.back().path);
  CHECK_FALSE(resumed.chooser.opened());
}

TEST_CASE("checkpoint revalidates accepted directory selection once after retirement") {
  Fixture original(FileDialogMode::SELECT_DIRECTORY);

  original.load();
  original.clickButton("Current folder");
  const auto oldJob = original.executor.jobs.size() - 1;
  const auto checkpoint = take(original.chooser.checkpoint());

  original.retireScene();
  CHECK(original.results.empty());
  Fixture resumed(FileDialogMode::SELECT_DIRECTORY);

  take(resumed.chooser.resume(checkpoint));
  original.executor.finish(oldJob);
  CHECK(resumed.results.empty());
  resumed.finishLatest();
  REQUIRE(resumed.results.size() == 1);
  REQUIRE(resumed.results.back().path);
  CHECK(*resumed.results.back().path == original.root);
  CHECK_FALSE(resumed.chooser.opened());
  resumed.step();
  CHECK(resumed.results.size() == 1);
}

TEST_CASE("checkpoint admission refusal remains closed and preserves the reusable value") {
  Fixture original;

  original.load();
  const auto checkpoint = take(original.chooser.checkpoint());

  original.retireScene();
  CHECK(original.results.empty());
  Fixture resumed;

  resumed.executor.reject = true;
  auto refused = resumed.chooser.resume(checkpoint);

  REQUIRE_FALSE(refused);
  CHECK(refused.error() == TreeError::WOULD_BLOCK);
  CHECK_FALSE(resumed.chooser.opened());
  CHECK(resumed.executor.jobs.empty());
  CHECK(resumed.results.empty());
  resumed.executor.reject = false;
  take(resumed.chooser.resume(checkpoint));
  resumed.finishLatest();
  CHECK(resumed.editorText("Path") == fileDialogDisplayPath(original.root));
  CHECK(resumed.chooser.opened());
}

TEST_CASE("checkpoint validates mounted state thread affinity and compatible policy") {
  Fixture source;
  ui::FileDialogCheckpoint empty;

  expectError(source.chooser.checkpoint(), TreeError::INVALID_ARGUMENT);
  expectError(source.chooser.resume(empty), TreeError::INVALID_ARGUMENT);
  source.load();
  const auto checkpoint = take(source.chooser.checkpoint());

  expectError(source.chooser.resume(checkpoint), TreeError::INVALID_ARGUMENT);
  std::optional<TreeError> foreignCapture, foreignResume;
  std::thread foreign([&] {
    if (const auto value = source.chooser.checkpoint(); !value) {
      foreignCapture = value.error();
    }

    if (const auto value = source.chooser.resume(checkpoint); !value) {
      foreignResume = value.error();
    }
  });

  foreign.join();
  CHECK(foreignCapture == TreeError::WRONG_THREAD);
  CHECK(foreignResume == TreeError::WRONG_THREAD);
  Fixture differentMode(FileDialogMode::SELECT_DIRECTORY);

  expectError(differentMode.chooser.resume(checkpoint), TreeError::INVALID_ARGUMENT);
  CHECK_FALSE(differentMode.chooser.opened());
  CHECK(differentMode.executor.jobs.empty());
  Fixture differentLimit(FileDialogMode::OPEN_FILE, false, 2);

  expectError(differentLimit.chooser.resume(checkpoint), TreeError::INVALID_ARGUMENT);
  CHECK_FALSE(differentLimit.chooser.opened());
  CHECK(differentLimit.executor.jobs.empty());
}

TEST_CASE("ready checkpoint keeps the resolved directory when process working directory changes") {
  Fixture original;
  Fixture resumed;

  struct CurrentDirectoryGuard {
    std::filesystem::path previous{std::filesystem::current_path()};

    ~CurrentDirectoryGuard() {
      std::error_code ignored;

      std::filesystem::current_path(previous, ignored);
    }
  };

  {
    CurrentDirectoryGuard restoreWorkingDirectory;

    std::filesystem::current_path(original.root);
    take(original.chooser.open(std::filesystem::path(".")));
    original.finishLatest();
    const auto resolvedDisplay = original.editorText("Path");
    const auto checkpoint = take(original.chooser.checkpoint());

    REQUIRE_FALSE(resolvedDisplay.empty());
    original.retireScene();
    CHECK(original.results.empty());
    std::filesystem::current_path(resumed.root);
    take(resumed.chooser.resume(checkpoint));
    resumed.finishLatest();
    CHECK(resumed.editorText("Path") == resolvedDisplay);
    resumed.focusRows();
    take(resumed.app->tree().read(take(resumed.app->router().focused()), [&](const Widget &widget) {
      CHECK(dynamic_cast<const LineEdit *>(&widget) == nullptr);
    }));
    resumed.key(InputKey::DOWN); // The book in the original directory follows empty/.
    resumed.key(InputKey::ENTER);
    resumed.finishLatest();
    REQUIRE(resumed.results.size() == 1);
    REQUIRE(resumed.results.back().path);
    CHECK(std::filesystem::equivalent(*resumed.results.back().path, original.root / "book.pdf"));
  }
}

TEST_CASE("file dialog keeps list pager and actions visible after wide to narrow resize and resume") {
  Fixture original(FileDialogMode::OPEN_FILE, false, 2);

  for (int index = 0; index < 5; ++index) {
    std::ofstream(original.root / ("item-" + std::to_string(index) + ".pdf")) << "original fixture";
  }

  original.resize({144, 36});
  original.load();
  original.focusEditor("Find");
  original.type("item-");
  original.finishLatest();
  original.clickButton("Next");
  original.finishLatest();
  original.key(InputKey::DOWN);

  const auto checkNarrowLayout = [](Fixture &fixture) {
    INFO("narrow chooser labels=" << fixture.labelTexts());
    const auto fullyVisible = [&](Node<Widget> node) {
      const auto geometry = take(fixture.app->tree().inspect(node)).geometry;

      INFO("local size=" << geometry.local.size().width << "x" << geometry.local.size().height);
      CHECK(geometry.valid);
      CHECK_FALSE(geometry.surface.empty());
      CHECK(geometry.clip.contains(geometry.surface));
    };

    fullyVisible(fixture.editor("Path"));
    fullyVisible(fixture.editor("Find"));

    for (const auto caption : {"Back", "Up", "Clear", "First", "Previous", "Next", "Open", "Cancel"}) {
      INFO("control=" << caption);
      fullyVisible(fixture.button(caption));
    }

#ifdef _WIN32
    fullyVisible(fixture.button("Drives"));
#else
    fullyVisible(fixture.button("Root"));
#endif
    fullyVisible(fixture.button("Home"));
    std::vector<Node<Widget>> pending{fixture.layer.node()};
    Node<Widget> position;

    for (std::size_t index = 0; index < pending.size(); ++index) {
      take(fixture.app->tree().read(pending[index], [&](const Widget &widget) {
        if (const auto *label = dynamic_cast<const Label *>(&widget);
            label && label->text().bytes().find("Page 2") != std::string_view::npos) {
          position = pending[index];
        }
      }));
      const auto snapshot = take(fixture.app->tree().inspect(pending[index]));

      pending.insert(pending.end(), snapshot.children.begin(), snapshot.children.end());
    }

    REQUIRE(position != Node<Widget>{});
    fullyVisible(position);
    fixture.focusRows();
    const auto rows = take(fixture.app->router().focused());
    const auto geometry = take(fixture.app->tree().inspect(rows)).geometry;

    CHECK(geometry.surface.size().height >= 1);
    fullyVisible(rows);
    CHECK(fixture.hasLabel("Page 2"));
  };

  original.resize({48, 18});
  checkNarrowLayout(original);
  const auto checkpoint = take(original.chooser.checkpoint());

  original.retireScene();
  CHECK(original.results.empty());
  Fixture resumed(FileDialogMode::OPEN_FILE, false, 2);

  resumed.resize({48, 18});
  take(resumed.chooser.resume(checkpoint));
  REQUIRE_FALSE(resumed.executor.jobs.empty());
  resumed.executor.finish(resumed.executor.jobs.size() - 1);
  resumed.step(); // Observe the first fresh-listing frame, without focus/input invalidation.
  const auto firstPaint = resumed.paintedRows();

  INFO("first resumed row cells=" << firstPaint);
  CHECK(firstPaint.find("item-2.pdf") != std::string::npos);
  CHECK(firstPaint.find("item-3.pdf") != std::string::npos);
  CHECK(resumed.hasLabel("Page 2 | 1-2 / 2+"));
  CHECK(resumed.editorText("Name") == "item-3.pdf");
  CHECK_FALSE(resumed.hasLabel("Cannot prepare directory view"));
  checkNarrowLayout(resumed);
  resumed.key(InputKey::ENTER);
  resumed.finishLatest();
  REQUIRE(resumed.results.size() == 1);
  REQUIRE(resumed.results.back().path);
  CHECK(*resumed.results.back().path == original.root / "item-3.pdf");
}

TEST_CASE("Types preserves the applied query and separate Find draft while restarting pages") {
  Fixture fixture(FileDialogMode::OPEN_FILE, false, 2, {".pdf"});

  for (int index = 0; index < 4; ++index) {
    std::ofstream(fixture.root / ("item-" + std::to_string(index) + ".pdf")) << "original fixture";
  }

  std::ofstream(fixture.root / "item-4.bin") << "unsupported matching fixture";
  std::ofstream(fixture.root / "unrelated.bin") << "excluded by Find in both type policies";
  fixture.load();
  fixture.focusEditor("Find");
  fixture.type("item-");
  fixture.finishLatest();
  fixture.clickButton("Next");
  fixture.finishLatest();
  REQUIRE(fixture.hasLabel("Page 2"));
  fixture.focusEditor("Find");
  fixture.input(KeyEvent{InputKey::CHARACTER, U'a', {.control = true}, KeyAction::PRESS});
  fixture.input(PasteInputEvent{"unsubmitted query draft"});
  const auto jobs = fixture.executor.jobs.size();

  fixture.executor.reject = true;
  fixture.clickButton("File types: Supported");
  CHECK(fixture.executor.jobs.size() == jobs);
  CHECK(fixture.editorText("Find") == "unsubmitted query draft");
  CHECK(fixture.hasLabel("Page 2"));
  fixture.executor.reject = false;
  fixture.clickButton("File types: Supported");
  fixture.finishLatest();
  CHECK(fixture.editorText("Find") == "unsubmitted query draft");
  take(fixture.app->tree().read(take(fixture.app->router().focused()), [&](const Widget &widget) {
    CHECK(dynamic_cast<const Control *>(&widget) == nullptr);
    CHECK(dynamic_cast<const LineEdit *>(&widget) == nullptr);
  }));
  CHECK(fixture.visible(fixture.button("File types: All")));
  CHECK(fixture.hasLabel("Page 1 | 1-2 / 2+"));
  CHECK_FALSE(take(fixture.app->tree().inspect(fixture.button("Previous"))).enabled);
  const auto firstPage = fixture.paintedRows();

  CHECK(firstPage.find("item-0.pdf") != std::string::npos);
  CHECK(firstPage.find("item-1.pdf") != std::string::npos);
  CHECK(firstPage.find("book.pdf") == std::string::npos);
  CHECK(firstPage.find("unrelated.bin") == std::string::npos);
  fixture.clickButton("Next");
  fixture.finishLatest();
  fixture.clickButton("Next");
  fixture.finishLatest();
  CHECK(fixture.hasLabel("Page 3 | 1-1 / 1"));
  CHECK(fixture.paintedRows().find("item-4.bin") != std::string::npos);
  fixture.clickButton("File types: All");
  fixture.finishLatest();
  CHECK(fixture.visible(fixture.button("File types: Supported")));
  CHECK(fixture.hasLabel("Page 1"));
  CHECK(fixture.editorText("Find") == "item-");
  fixture.clickButton("Next");
  fixture.finishLatest();
  CHECK(fixture.hasLabel("Page 2"));
  CHECK_FALSE(take(fixture.app->tree().inspect(fixture.button("Next"))).enabled);
  CHECK(fixture.paintedRows().find("item-4.bin") == std::string::npos);
  fixture.clickButton("File types: Supported");
  fixture.focusEditor("Find");
  fixture.input(KeyEvent{InputKey::CHARACTER, U'a', {.control = true}, KeyAction::PRESS});
  fixture.input(PasteInputEvent{"newer draft during type change"});
  fixture.finishLatest();
  CHECK(fixture.visible(fixture.button("File types: All")));
  CHECK(fixture.editorText("Find") == "newer draft during type change");
  CHECK(take(fixture.app->router().focused()) == fixture.editor("Find"));
}

TEST_CASE("Explorer single-entry layouts stay compact and keep Places and primary actions reachable") {
  for (const auto viewport : {CellSize{48, 18}, CellSize{144, 36}}) {
    Fixture fixture;
    const auto directory = fixture.root / "empty";

    {
      std::ofstream file(directory / "single.pdf");

      REQUIRE(file.is_open());
      file << "single native entry";
    }

    fixture.resize(viewport);
    take(fixture.chooser.open(directory));
    REQUIRE_FALSE(fixture.executor.jobs.empty());
    fixture.executor.finish(fixture.executor.jobs.size() - 1);
    fixture.step(); // The first metadata frame must already include Name and position.
    const auto rows = take(fixture.app->router().focused());
    bool listing{};

    take(fixture.app->tree().read(rows, [&](const Widget &widget) {
      listing = dynamic_cast<const SizedWidget *>(&widget) && !dynamic_cast<const Layout *>(&widget) &&
                !dynamic_cast<const Control *>(&widget) && !dynamic_cast<const LineEdit *>(&widget);
    }));
    REQUIRE(listing);
    const auto rowBounds = take(fixture.app->tree().inspect(rows)).geometry.surface;
    const auto home = take(fixture.app->tree().inspect(fixture.button("Home"))).geometry.surface;
    const auto open = take(fixture.app->tree().inspect(fixture.button("Open"))).geometry;
    const auto cancel = take(fixture.app->tree().inspect(fixture.button("Cancel"))).geometry;

    CHECK(rowBounds.size().height == 1);
    CHECK(fixture.hasLabel("1 item"));
    CHECK_FALSE(fixture.visible(fixture.button("Next", false)));
    CHECK_FALSE(fixture.visible(fixture.button("First", false)));
    CHECK(open.clip.contains(open.surface));
    CHECK(cancel.clip.contains(cancel.surface));
    CHECK(cancel.surface.origin().y == open.surface.origin().y);
    CHECK(cancel.surface.origin().x < open.surface.origin().x);
    CHECK(fixture.editorText("Name") == "single.pdf");
    CHECK_FALSE(fixture.hasLabel("Cannot prepare directory view"));
    CHECK_FALSE(fixture.hasLabel("Enter"));
    CHECK_FALSE(fixture.hasLabel("Esc"));
    CHECK_FALSE(fixture.hasLabel("Tab"));

    const auto path = take(fixture.app->tree().inspect(fixture.editor("Path"))).geometry.surface;
    const auto find = take(fixture.app->tree().inspect(fixture.editor("Find"))).geometry.surface;
    const auto name = take(fixture.app->tree().inspect(fixture.editor("Name"))).geometry.surface;

    CHECK(path.origin().x == find.origin().x);
    CHECK(path.origin().x == name.origin().x);
    CHECK(find.origin().y == path.origin().y + 3); // Path/navigation, then one section gap.
    CHECK(open.surface.origin().y == name.origin().y + 1);
    CHECK(rowBounds.origin().y == find.origin().y + (viewport.width >= 100 ? 2 : 1));

    if (viewport.width >= 100)
      CHECK(home.origin().x < rowBounds.origin().x);
    else
      CHECK(home.origin().y < rowBounds.origin().y);

    fixture.input(KeyEvent{InputKey::CHARACTER, U'l', {.control = true}, KeyAction::PRESS});
    fixture.step();
    CHECK(take(fixture.app->router().focused()) == fixture.editor("Path"));
    fixture.focusRows();
    fixture.key(InputKey::ENTER);
    fixture.finishLatest();
    REQUIRE(fixture.results.size() == 1);
    REQUIRE(fixture.results.back().path);
    CHECK(*fixture.results.back().path == directory / "single.pdf");
  }
}

TEST_CASE("Explorer paints a unified surface with subtle fields and a real primary action") {
  for (unsigned theme = 0; theme < 3; ++theme) {
    Fixture fixture;

    if (theme)
      take(fixture.scene->theme(theme == 1 ? nordTheme() : catppuccinLatteTheme()));

    fixture.resize({144, 36});
    fixture.load();

    std::vector<Node<Widget>> pending{fixture.layer.node()};
    Node<Widget> heading;

    for (std::size_t index = 0; index < pending.size(); ++index) {
      const auto node = pending[index];

      if (!fixture.visible(node))
        continue;

      bool matches{};

      take(fixture.app->tree().read(node, [&](const Widget &widget) {
        const auto *label = dynamic_cast<const Label *>(&widget);

        matches = label && label->text().bytes() == "Type";
      }));

      if (matches) {
        heading = node;

        break;
      }

      const auto snapshot = take(fixture.app->tree().inspect(node));

      pending.insert(pending.end(), snapshot.children.begin(), snapshot.children.end());
    }

    REQUIRE(heading != Node<Widget>{});

    const auto headingGeometry = take(fixture.app->tree().inspect(heading)).geometry;
    const auto rows = take(fixture.app->router().focused());
    bool focusedList{};

    take(fixture.app->tree().read(rows, [&](const Widget &widget) {
      focusedList = dynamic_cast<const SizedWidget *>(&widget) && !dynamic_cast<const Layout *>(&widget) &&
                    !dynamic_cast<const Control *>(&widget) && !dynamic_cast<const LineEdit *>(&widget);
    }));

    const auto rowBounds = take(fixture.app->tree().inspect(rows)).geometry.surface;
    const auto path = take(fixture.app->tree().inspect(fixture.editor("Path"))).geometry.surface;
    const auto find = take(fixture.app->tree().inspect(fixture.editor("Find"))).geometry.surface;
    const auto name = take(fixture.app->tree().inspect(fixture.editor("Name"))).geometry.surface;
    const auto open = take(fixture.app->tree().inspect(fixture.button("Open"))).geometry.surface;
    const auto cancel = take(fixture.app->tree().inspect(fixture.button("Cancel"))).geometry.surface;
    auto frame = fixture.paintedDialog();
    const auto inputCell = take(frame.at(path.origin()));
    const auto guessedHeading = CellPoint{rowBounds.origin().x, rowBounds.origin().y - 1};
    const auto guessedCell = take(frame.at(guessedHeading));
    const auto headingCell = take(frame.at(headingGeometry.surface.origin()));
    const auto listCell = take(frame.at({rowBounds.origin().x, rowBounds.origin().y + 1}));
    const auto primary = take(frame.at(open.origin()));
    const auto secondary = take(frame.at(cancel.origin()));
    const auto gap = take(frame.at({path.origin().x - 1, path.origin().y}));
    const auto selected = take(frame.at(rowBounds.origin()));
    const auto rgb = [](const std::optional<RgbColor> &color) {
      return color ? std::to_string(color->red) + "," + std::to_string(color->green) + "," + std::to_string(color->blue)
                   : std::string("default");
    };

    INFO("theme=" << theme << "; focused-list=" << focusedList << "; rows=" << rowBounds.origin().x << ","
                  << rowBounds.origin().y << "; Type=" << headingGeometry.surface.origin().x << ","
                  << headingGeometry.surface.origin().y
                  << "; guessed-on-header-row=" << (guessedHeading.y == headingGeometry.surface.origin().y)
                  << "; guessed-glyph=" << guessedCell.glyph << "; guessed-fore=" << rgb(guessedCell.style.foreground)
                  << "; guessed-back=" << rgb(guessedCell.style.background) << "; Type-glyph=" << headingCell.glyph
                  << "; Type-fore=" << rgb(headingCell.style.foreground)
                  << "; Type-back=" << rgb(headingCell.style.background));
    CHECK(headingGeometry.valid);
    CHECK(headingGeometry.clip.contains(headingGeometry.surface));
    CHECK(headingCell.glyph == "T");

    CHECK(inputCell.style.background != headingCell.style.background);
    CHECK(inputCell.style.background == take(frame.at(find.origin())).style.background);
    CHECK(inputCell.style.background == take(frame.at(name.origin())).style.background);
    CHECK(listCell.style.background == headingCell.style.background);
    CHECK(secondary.style.background == headingCell.style.background);
    CHECK(gap.style.background == headingCell.style.background);
    CHECK(primary.style.background != secondary.style.background);
    CHECK(selected.style.background == primary.style.background);
    CHECK(primary.glyph == "[");
    CHECK(secondary.glyph == "[");
    CHECK(take(frame.at({open.origin().x + open.size().width - 1, open.origin().y})).glyph == "]");
    CHECK(take(frame.at({cancel.origin().x + cancel.size().width - 1, cancel.origin().y})).glyph == "]");
    CHECK(primary.style.bold);
    CHECK(headingCell.style.bold);

    const auto luminance = [](RgbColor color) {
      const auto channel = [](std::uint8_t value) {
        const auto normalized = value / 255.0;

        return normalized <= 0.04045 ? normalized / 12.92 : std::pow((normalized + 0.055) / 1.055, 2.4);
      };

      return channel(color.red) * 0.2126 + channel(color.green) * 0.7152 + channel(color.blue) * 0.0722;
    };

    for (const auto style : {inputCell.style, headingCell.style, secondary.style}) {
      REQUIRE(style.foreground);
      REQUIRE(style.background);

      const auto fore = luminance(*style.foreground);
      const auto back = luminance(*style.background);

      CHECK((std::max(fore, back) + 0.05) / (std::min(fore, back) + 0.05) >= 4.5);
    }
  }
}

TEST_CASE("Explorer transfers Places focus to the visible counterpart across live resizing") {
  Fixture fixture;

  fixture.resize({144, 36});
  fixture.load();
  const auto widePlaces = fixture.button(LOCATION_BUTTON);
  const auto jobs = fixture.executor.jobs.size();

  take(fixture.app->router().setFocus(widePlaces));
  fixture.resize({48, 18});
  const auto compactPlaces = fixture.button(LOCATION_BUTTON);

  CHECK(compactPlaces != widePlaces);
  CHECK(take(fixture.app->router().focused()) == compactPlaces);
  CHECK_FALSE(fixture.visible(widePlaces));
  fixture.resize({144, 36});
  CHECK(take(fixture.app->router().focused()) == widePlaces);
  CHECK_FALSE(fixture.visible(compactPlaces));
  CHECK(fixture.executor.jobs.size() == jobs);
  fixture.key(InputKey::ENTER);
  fixture.finishLatest();
  CHECK(fixture.editorText("Path").empty());
  CHECK(fixture.results.empty());
}

TEST_CASE("Name keeps newer drafts while native row selection changes and validates relative candidates") {
  Fixture fixture;

  fixture.load();
  fixture.key(InputKey::DOWN);
  CHECK(fixture.editorText("Name") == "book.pdf");
  fixture.focusEditor("Name");
  fixture.input(KeyEvent{InputKey::CHARACTER, U'a', {.control = true}, KeyAction::PRESS});
  fixture.input(PasteInputEvent{"not-created.pdf"});
  fixture.focusRows();
  fixture.key(InputKey::UP);
  CHECK(fixture.editorText("Name") == "not-created.pdf");
  fixture.clickButton("Open");
  fixture.finishLatest();
  CHECK(fixture.chooser.opened());
  CHECK(fixture.results.empty());
  CHECK(fixture.editorText("Name") == "not-created.pdf");
  fixture.focusEditor("Name");
  fixture.type("book.pdf");
  fixture.finishLatest();
  REQUIRE(fixture.results.size() == 1);
  REQUIRE(fixture.results.back().path);
  CHECK(*fixture.results.back().path == fixture.root / "book.pdf");
}

TEST_CASE("Open follows the latest native row when several inputs precede service and render") {
  Fixture fixture;

  {
    std::ofstream file(fixture.root / "alpha.pdf");

    REQUIRE(file.is_open());
    file << "preceding generated Name candidate";
  }

  fixture.load();
  fixture.key(InputKey::DOWN); // empty/ -> alpha.pdf, with one completed presentation.
  REQUIRE(fixture.editorText("Name") == "alpha.pdf");
  const auto jobs = fixture.executor.jobs.size();

  fixture.input(KeyEvent{InputKey::DOWN, {}, {}, KeyAction::PRESS}); // alpha.pdf -> book.pdf.
  take(fixture.app->router().setFocus(fixture.button("Open")));
  fixture.input(KeyEvent{InputKey::ENTER, {}, {}, KeyAction::PRESS});
  REQUIRE(fixture.executor.jobs.size() == jobs + 1);
  fixture.finishLatest();
  REQUIRE(fixture.results.size() == 1);
  REQUIRE(fixture.results.back().path);
  CHECK(*fixture.results.back().path == fixture.root / "book.pdf");
}

TEST_CASE("Folder candidate rejects a file and explicitly selects a worker-validated native folder") {
  Fixture fixture(FileDialogMode::SELECT_DIRECTORY);

  fixture.load();
  fixture.focusEditor("Folder");
  fixture.type("book.pdf");
  fixture.finishLatest();
  CHECK(fixture.chooser.opened());
  CHECK(fixture.results.empty());
  CHECK(fixture.editorText("Folder") == "book.pdf");
  fixture.focusEditor("Folder");
  fixture.type("empty");
  fixture.finishLatest();
  REQUIRE(fixture.results.size() == 1);
  REQUIRE(fixture.results.back().path);
  CHECK(*fixture.results.back().path == fixture.root / "empty");
}

TEST_CASE("Explorer checkpoints retain independent Name draft focus and native directory after resize") {
  Fixture original;

  original.resize({144, 36});
  original.load();
  original.key(InputKey::DOWN);
  original.focusEditor("Name");
  original.input(KeyEvent{InputKey::CHARACTER, U'a', {.control = true}, KeyAction::PRESS});
  original.input(PasteInputEvent{"unsubmitted-name.pdf"});
  const auto checkpoint = take(original.chooser.checkpoint());

  original.retireScene();
  Fixture resumed;

  resumed.resize({48, 18});
  take(resumed.chooser.resume(checkpoint));
  resumed.finishLatest();
  CHECK(resumed.editorText("Name") == "unsubmitted-name.pdf");
  CHECK(take(resumed.app->router().focused()) == resumed.editor("Name"));
  resumed.resize({144, 36});
  CHECK(resumed.editorText("Name") == "unsubmitted-name.pdf");
  CHECK(take(resumed.app->router().focused()) == resumed.editor("Name"));
  resumed.type("book.pdf");
  resumed.finishLatest();
  REQUIRE(resumed.results.size() == 1);
  REQUIRE(resumed.results.back().path);
  CHECK(*resumed.results.back().path == original.root / "book.pdf");
}

TEST_CASE("Explorer reaches the last of 19501 native names and filters beyond the legacy visit limit") {
  const auto caseStarted = std::chrono::steady_clock::now();
  auto phaseStarted = caseStarted;
  const auto reportPhase = [&](const char *name, unsigned page = 0) {
    const auto now = std::chrono::steady_clock::now();
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - phaseStarted).count();
    const auto total = std::chrono::duration_cast<std::chrono::milliseconds>(now - caseStarted).count();

    std::fprintf(stderr, "FILE_DIALOG LARGE_PHASE %s page=%u elapsed_ms=%lld total_ms=%lld\n", name, page,
                 static_cast<long long>(elapsed), static_cast<long long>(total));
    std::fflush(stderr);
    phaseStarted = now;
  };

  Fixture fixture(FileDialogMode::OPEN_FILE, false, 2048);

  reportPhase("fixture created");

  const auto directory = fixture.root / "large";

  REQUIRE(std::filesystem::create_directory(directory));

  constexpr unsigned RECORD_COUNT = 19500;
  constexpr unsigned WRITER_COUNT = 2;
  std::array<bool, RECORD_COUNT> opened{};
  std::array<std::exception_ptr, WRITER_COUNT> failures{};

  // Empty regular files retain every native path. Keep setup on two writers,
  // with all assertions on this thread after both writers have joined.
  {
    std::array<std::jthread, WRITER_COUNT> writers;

    for (unsigned writer = 0; writer < WRITER_COUNT; ++writer) {
      writers[writer] = std::jthread([&, writer] {
        try {
          const auto begin = RECORD_COUNT * writer / WRITER_COUNT;
          const auto end = RECORD_COUNT * (writer + 1) / WRITER_COUNT;

          for (unsigned index = begin; index < end; ++index) {
            std::ofstream file(directory / ("record-" + std::to_string(100000 + index) + ".txt"));

            opened[index] = file.is_open();
          }
        } catch (...) {
          failures[writer] = std::current_exception();
        }
      });
    }
  }

  for (const auto &failure : failures) {
    if (failure) {
      std::rethrow_exception(failure);
    }
  }

  for (const bool wasOpened : opened) {
    REQUIRE(wasOpened);
  }

  const auto last = directory / std::filesystem::path(u8"zz-книга.txt");

  {
    std::ofstream file(last);

    REQUIRE(file.is_open());
  }

  reportPhase("native files created");
  fixture.resize({48, 18});
  take(fixture.chooser.open(directory));
  fixture.finishLatest();

  reportPhase("initial page loaded");

  for (unsigned page = 1; page <= 10; ++page) {
    reportPhase("page ready", page);
    CHECK(fixture.hasLabel("Page " + std::to_string(page)));
    fixture.key(InputKey::HOME);
    const auto first = fixture.paintedRows();

    CHECK(first.find("record-" + std::to_string(100000 + (page - 1) * 2048) + ".txt") != std::string::npos);

    if (page != 10) {
      fixture.key(InputKey::END);
      CHECK(fixture.paintedRows().find("record-" + std::to_string(100000 + page * 2048 - 1) + ".txt") !=
            std::string::npos);
      fixture.clickButton("Next");
      fixture.finishLatest();
    }
  }

  fixture.key(InputKey::END);
  CHECK(fixture.paintedRows().find(reinterpret_cast<const char *>(u8"zz-книга.txt")) != std::string::npos);

  reportPhase("pagination complete");

  fixture.focusEditor("Find");
  fixture.type(reinterpret_cast<const char *>(u8"КНИГА"));
  fixture.finishLatest();

  reportPhase("Find complete");

  CHECK(fixture.hasLabel("1 item"));
  CHECK_FALSE(fixture.visible(fixture.button("Next", false)));
  CHECK(fixture.paintedRows().find(reinterpret_cast<const char *>(u8"zz-книга.txt")) != std::string::npos);
  fixture.key(InputKey::ENTER);
  fixture.finishLatest();

  reportPhase("selection complete");

  REQUIRE(fixture.results.size() == 1);
  REQUIRE(fixture.results.back().path);
  CHECK(*fixture.results.back().path == last);

  // The existing CASE_END marker includes Fixture destruction after this phase.
  reportPhase("cleanup begins");
}

TEST_CASE("file dialog actions keep visible contours and focus in narrow and wide themes") {
  for (const bool light : {false, true}) {
    for (const auto viewport : {CellSize{48, 18}, CellSize{144, 36}}) {
      for (const auto mode : {FileDialogMode::OPEN_FILE, FileDialogMode::SELECT_DIRECTORY}) {
        Fixture fixture(mode, false, 2, {".pdf"});

        take(fixture.scene->theme(light ? catppuccinLatteTheme() : nordTheme()));
        fixture.resize(viewport);

        for (const auto name : {"first", "second", "third"}) {
          REQUIRE(std::filesystem::create_directory(fixture.root / name));
        }

        fixture.load();
        auto frame = fixture.paintedDialog();
        const auto checkContour = [&](std::string_view caption) {
          const auto button = fixture.button(caption);
          const auto geometry = take(fixture.app->tree().inspect(button)).geometry;

          INFO("light=" << light << "; width=" << viewport.width << "; action=" << caption);
          REQUIRE(geometry.valid);
          CHECK(geometry.clip.contains(geometry.surface));
          CHECK(take(frame.at(geometry.surface.origin())).glyph == "[");
          const auto right =
            CellPoint{geometry.surface.origin().x + geometry.surface.size().width - 1, geometry.surface.origin().y};

          CHECK(take(frame.at(right)).glyph == "]");
          std::string painted;

          for (int offset = 0; offset < geometry.surface.size().width; ++offset) {
            painted += take(frame.at({geometry.surface.origin().x + offset, geometry.surface.origin().y})).glyph;
          }

          CHECK(painted.find(caption) != std::string::npos);
        };

        for (const auto caption : {"Back", "Up", "Home", "Clear", "First", "Previous", "Next", "Cancel"}) {
          checkContour(caption);
        }

#ifdef _WIN32
        checkContour("Drives");
#else
        checkContour("Root");
#endif
        checkContour(mode == FileDialogMode::OPEN_FILE ? "Open" : "Select folder");
        checkContour(mode == FileDialogMode::OPEN_FILE ? "File types: Supported" : "Current folder");
        const auto back = take(fixture.app->tree().inspect(fixture.button("Back"))).geometry.surface.origin();
        const auto cancel = take(fixture.app->tree().inspect(fixture.button("Cancel"))).geometry.surface.origin();

        CHECK_FALSE(take(fixture.app->tree().inspect(fixture.button("Back"))).enabled);
        CHECK(take(frame.at(back)).style.foreground != take(frame.at(cancel)).style.foreground);
        take(fixture.app->router().setFocus(fixture.button("Cancel")));
        fixture.step();
        frame = fixture.paintedDialog();
        const auto focused = take(frame.at(cancel));

        CHECK(focused.style.bold == true);
        CHECK(focused.style.underline == true);
      }
    }
  }
}

namespace {
// Report the active case before a hosted timeout without logging individual assertions.
class FileDialogProgress final : public doctest::IReporter {
public:
  explicit FileDialogProgress(const doctest::ContextOptions &) {
  }

  void report_query(const doctest::QueryData &) override {
  }

  void test_run_start() override {
  }

  void test_run_end(const doctest::TestRunStats &) override {
  }

  void test_case_start(const doctest::TestCaseData &data) override {
    name_ = data.m_name;
    started_ = std::chrono::steady_clock::now();
    std::fprintf(stderr, "FILE_DIALOG CASE_BEGIN %s\n", name_);
    std::fflush(stderr);
  }

  void test_case_reenter(const doctest::TestCaseData &) override {
  }

  void test_case_end(const doctest::CurrentTestCaseStats &) override {
    const auto elapsed =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started_).count();
    std::fprintf(stderr, "FILE_DIALOG CASE_END %s elapsed_ms=%lld\n", name_, static_cast<long long>(elapsed));
    std::fflush(stderr);
  }

  void test_case_exception(const doctest::TestCaseException &) override {
    std::fprintf(stderr, "FILE_DIALOG CASE_EXCEPTION %s\n", name_);
    std::fflush(stderr);
  }

  void subcase_start(const doctest::SubcaseSignature &) override {
  }

  void subcase_end() override {
  }

  void log_assert(const doctest::AssertData &) override {
  }

  void log_message(const doctest::MessageData &) override {
  }

  void test_case_skipped(const doctest::TestCaseData &) override {
  }

private:
  const char *name_{""};
  std::chrono::steady_clock::time_point started_{};
};

DOCTEST_REGISTER_LISTENER("file-dialog-progress", 0, FileDialogProgress);
} // namespace
