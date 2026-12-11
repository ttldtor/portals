// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>
#include <portals/ui.hpp>
#include <portals/ui_file_dialog.hpp>

#include <chrono>
#include <cstdlib>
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

class Executor final : public BackgroundExecutor {
public:
  std::vector<std::shared_ptr<BackgroundJob>> jobs;
  bool reject{};

  std::expected<BackgroundTicket, BackgroundError> submit(std::unique_ptr<BackgroundJob> &job) override {
    if (reject) {
      return std::unexpected(BackgroundError::WOULD_BLOCK);
    }

    jobs.emplace_back(std::move(job));
    return BackgroundTicket(jobs.back());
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

  TerminalRead poll(std::stop_token) override {
    return {TerminalStatus::DEADLINE};
  }

  std::expected<CellSize, TerminalError> size() const override {
    return CellSize{80, 24};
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

  explicit Fixture(FileDialogMode mode = FileDialogMode::OPEN_FILE, bool asPathPicker = false) {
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
        ui::overlayHost(ui::button(opener, "Open",
                                   [picker = chooser] {
                                     return picker.open();
                                   }),
                        ui::fileDialog(chooser, {.mode = mode, .initialDirectory = root}, [&](FileDialogResult value) {
                          results.push_back(std::move(value));
                        }).reference(layer))));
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

  void step() {
    now += 40;
    take(app->step());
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

  Node<Widget> button(std::string_view caption) {
    std::vector<Node<Widget>> pending{layer.node()};

    while (!pending.empty()) {
      const auto node = pending.back();

      pending.pop_back();
      bool matches{};

      take(app->tree().read(node, [&](const Widget &widget) {
        const auto *button = dynamic_cast<const Button *>(&widget);

        matches = button && button->text().bytes() == caption;
      }));

      if (matches) {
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
  const auto pathbar = take(fixture.app->router().focused());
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
  const auto pathbar = take(fixture.app->router().focused());

  fixture.executor.finish(0);
  fixture.step();
  std::string initialDisplay;

  take(fixture.app->tree().read(pathbar, [&](const Widget &widget) {
    if (const auto *editor = dynamic_cast<const LineEdit *>(&widget)) {
      initialDisplay = editor->text().bytes();
    }
  }));
  CHECK(initialDisplay == fileDialogDisplayPath(fixture.root / "empty"));
  fixture.key(InputKey::TAB);   // Parent.
  fixture.key(InputKey::ENTER); // Request the owned fixture parent.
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
  fixture.key(InputKey::TAB);   // Parent.
  fixture.key(InputKey::TAB);   // Drives/Root.
  fixture.key(InputKey::TAB);   // Listing (Home/filter disabled).
  fixture.key(InputKey::ENTER); // Navigate the rendered directory, never select by a new index.
  REQUIRE(fixture.executor.jobs.size() == 2);
  fixture.executor.finish(1);
  fixture.step();
  CHECK(fixture.results.empty());
  CHECK(fixture.chooser.opened());
  fixture.key(InputKey::TAB); // Select.
  fixture.key(InputKey::ENTER);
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
  fixture.key(InputKey::TAB);   // Parent.
  fixture.key(InputKey::ENTER); // Navigate back to the nonempty parent.
  REQUIRE(fixture.executor.jobs.size() == 2);
  fixture.executor.finish(1);
  fixture.step();
  fixture.key(InputKey::TAB); // Drives/Root.
  fixture.key(InputKey::TAB); // Listing, with its first child selected.
  fixture.key(InputKey::TAB); // Select.
  fixture.key(InputKey::TAB); // Current folder.
  fixture.key(InputKey::ENTER);
  REQUIRE(fixture.executor.jobs.size() == 3);
  CHECK(fixture.results.empty());
  fixture.executor.finish(2);
  fixture.step();
  REQUIRE(fixture.results.size() == 1);
  REQUIRE(fixture.results.front().path);
  CHECK(*fixture.results.front().path == fixture.root);
}

TEST_CASE("directory Select still chooses the selected child instead of current folder") {
  Fixture fixture(FileDialogMode::SELECT_DIRECTORY);

  fixture.load();
  fixture.key(InputKey::TAB); // Parent.
  fixture.key(InputKey::TAB); // Drives/Root.
  fixture.key(InputKey::TAB); // Listing, with its first child selected.
  fixture.key(InputKey::TAB); // Select.
  fixture.key(InputKey::ENTER);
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
  const auto pathbar = take(fixture.app->router().focused());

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
  fixture.clickButton("Parent"); // A virtual list has no filesystem parent to select.
  CHECK(fixture.executor.jobs.size() == 2);
  fixture.key(InputKey::ESCAPE);
  REQUIRE(fixture.results.size() == 1);
  CHECK_FALSE(fixture.results.front().path);
}

TEST_CASE("Parent at a filesystem root enters locations and Open navigates its selected drive") {
  Fixture fixture;

  take(fixture.chooser.open(fixture.root.root_path()));
  const auto pathbar = take(fixture.app->router().focused());

  fixture.executor.finish(0);
  fixture.step();
  fixture.clickButton("Parent");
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
  fixture.key(InputKey::TAB); // Listing after Drives/Root (Home/filter disabled).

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
  fixture.key(InputKey::TAB); // Listing after Drives/Root.

  for (std::size_t offset = 0; offset < index; ++offset) {
    fixture.key(InputKey::DOWN);
  }

  CHECK_FALSE(take(fixture.app->tree().inspect(fixture.button("Current folder"))).enabled);
  fixture.clickButton("Select");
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
  bool expectedDirectoryDisplayed{};

  take(fixture.app->tree().read(take(fixture.app->router().focused()), [&](const Widget &widget) {
    const auto *editor = dynamic_cast<const LineEdit *>(&widget);

    expectedDirectoryDisplayed = editor && editor->text().bytes() == fileDialogDisplayPath(fixture.root);
  }));
  CHECK(expectedDirectoryDisplayed);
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
  bool expectedDirectoryDisplayed{};

  take(fixture.app->tree().read(take(fixture.app->router().focused()), [&](const Widget &widget) {
    const auto *editor = dynamic_cast<const LineEdit *>(&widget);

    expectedDirectoryDisplayed = editor && editor->text().bytes() == fileDialogDisplayPath(fixture.root);
  }));
  CHECK(expectedDirectoryDisplayed);
  fixture.key(InputKey::TAB); // Parent.
  fixture.key(InputKey::TAB); // Drives/Root.
  fixture.key(InputKey::TAB); // Listing, with a child selected.
  fixture.key(InputKey::TAB); // Select.
  fixture.key(InputKey::TAB); // Current folder.
  fixture.key(InputKey::ENTER);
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
