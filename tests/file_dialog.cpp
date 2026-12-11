// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>
#include <portals/file_dialog.hpp>

#include <atomic>
#include <chrono>
#include <fstream>
#include <thread>

namespace {
using namespace portals;

template <class T, class E> T take(std::expected<T, E> value) {
  REQUIRE(value);

  if constexpr (!std::is_void_v<T>) {
    return std::move(*value);
  }
}

struct Files {
  std::filesystem::path root;

  Files() {
    static std::atomic<unsigned> serial{};
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();

    root = std::filesystem::temp_directory_path() /
           ("portals-file-dialog-" + std::to_string(stamp) + "-" + std::to_string(++serial));
    REQUIRE(std::filesystem::create_directory(root));
    REQUIRE(std::filesystem::create_directory(root / "z-directory"));
    REQUIRE(std::filesystem::create_directory(root / "empty"));
    std::ofstream(root / "a.PDF") << "original test fixture";
    std::ofstream(root / "b.txt") << "original test fixture";
    std::ofstream(root / std::filesystem::path(u8"c-книга.pdf")) << "original test fixture";
  }

  ~Files() {
    std::error_code ignored;

    std::filesystem::remove_all(root, ignored);
  }
};

class ManualExecutor final : public BackgroundExecutor {
public:
  std::vector<std::shared_ptr<BackgroundJob>> jobs;
  bool reject{};
  unsigned submitted{};
  std::thread::id worker;

  std::expected<BackgroundTicket, BackgroundError> submit(std::unique_ptr<BackgroundJob> &job) override {
    if (reject) {
      return std::unexpected(BackgroundError::WOULD_BLOCK);
    }

    jobs.push_back(std::shared_ptr<BackgroundJob>(std::move(job)));
    ++submitted;
    return BackgroundTicket(jobs.back());
  }

  void service() noexcept override {
  }

  std::uint64_t capacityEpoch() const noexcept override {
    return 1;
  }

  void finish(std::size_t index) {
    std::expected<void, AsyncError> published;
    const auto job = jobs.at(index);
    std::thread thread([&] {
      worker = std::this_thread::get_id();
      job->run(job->stopToken());
      published = job->publish();
    });

    thread.join();
    CHECK((published || published.error() == AsyncError::CANCELLED));
    jobs[index].reset();
  }
};
} // namespace

TEST_CASE("metadata listing is bounded sorted owning and filterable") {
  Files files;
  FileDialogOptions options;

  options.suffixes = {".pdf"};

  const auto listing = take(readFileDialog(options, files.root, 7));

  CHECK(listing->generation == 7);
  CHECK(listing->status == FileDialogStatus::READY);
  REQUIRE(listing->entries.size() == 4);
  CHECK(listing->entries[0].directory);
  CHECK(listing->entries[1].directory);
  CHECK_FALSE(listing->entries[2].directory);
  CHECK(listing->entries[2].path.filename() == "a.PDF");
  CHECK(listing->entries[3].path.filename() == std::filesystem::path(u8"c-книга.pdf"));
  CHECK(listing->entries[0].token != listing->entries[1].token);
  CHECK(listing->directory.is_absolute());
  CHECK(take(readFileDialog(options, files.root, 8, false, true))->entries.size() == 5);
  CHECK(take(readFileDialog(options, files.root / "empty", 9))->entries.empty());

  options.maxEntries = 2;

  const auto truncated = take(readFileDialog(options, files.root, 10));

  CHECK(truncated->status == FileDialogStatus::TRUNCATED);
  CHECK(truncated->entries.size() <= 2);
  CHECK(take(readFileDialog(options, files.root / "b.txt", 11, true))->status == FileDialogStatus::SELECTED);

  options.maxEntries = 1;
  options.maxVisitedEntries = 1;

  CHECK(take(readFileDialog(options, files.root, 12))->visitedEntries == 1);
}

TEST_CASE("selection validates native type and limits without rewriting path") {
  Files files;
  FileDialogOptions options;

  CHECK(take(readFileDialog(options, files.root, 1, true))->status == FileDialogStatus::UNAVAILABLE);
  CHECK(take(readFileDialog(options, files.root / "missing", 2))->status == FileDialogStatus::UNAVAILABLE);
  CHECK(take(readFileDialog(options, {}, 3))->status == FileDialogStatus::INVALID_PATH);

  options.mode = FileDialogMode::SELECT_DIRECTORY;

  CHECK(take(readFileDialog(options, files.root, 4, true))->status == FileDialogStatus::SELECTED);
  CHECK(take(readFileDialog(options, files.root / "a.PDF", 5, true))->status == FileDialogStatus::UNAVAILABLE);
  CHECK(take(readFileDialog(options, files.root, 6))->entries.size() == 2);

  options.maxRetainedBytes =
    sizeof(FileDialogListing) + files.root.native().size() * sizeof(std::filesystem::path::value_type) + 1;

  CHECK(take(readFileDialog(options, files.root, 7))->status == FileDialogStatus::TRUNCATED);

  options.maxPathUnits = 1;

  CHECK(take(readFileDialog(options, files.root, 8))->status == FileDialogStatus::INVALID_PATH);

  const std::filesystem::path hostile(std::string("abc\x1b\n") + "name");

  CHECK(fileDialogDisplayPath(hostile) == "abc??name");
  CHECK(hostile.native() != std::filesystem::path(fileDialogDisplayPath(hostile)).native());
  CHECK(fileDialogDisplayPath(std::filesystem::path(u8"книга.pdf")) ==
        std::string(reinterpret_cast<const char *>(u8"книга.pdf")));
}

TEST_CASE("location discovery lists bounded owning roots without a current directory") {
  FileDialogOptions options;

  options.suffixes = {".does-not-filter-locations"};
  const auto locations = take(readFileDialogLocations(options, 23));

  CHECK(locations->locations);
  CHECK(locations->directory.empty());
  CHECK(locations->generation == 23);
  CHECK(locations->status == FileDialogStatus::READY);
  REQUIRE_FALSE(locations->entries.empty());
  CHECK(locations->entries.size() == locations->visitedEntries);

  std::filesystem::path previous;

  for (const auto &entry : locations->entries) {
    CHECK(entry.token != 0);
    CHECK(entry.directory);
    CHECK(entry.path.is_absolute());
    CHECK(entry.path == entry.path.root_path());
    CHECK(entry.label == fileDialogDisplayPath(entry.path));
    CHECK((previous.empty() || previous.native() < entry.path.native()));
    previous = entry.path;
  }

#ifndef _WIN32
  REQUIRE(locations->entries.size() == 1);
  CHECK(locations->entries.front().path == "/");
#endif
  options.maxEntries = 1;
  options.maxVisitedEntries = 1;
  const auto bounded = take(readFileDialogLocations(options, 24));

  CHECK(bounded->entries.size() == 1);
  CHECK(bounded->visitedEntries == 1);
  CHECK(bounded->status == (locations->entries.size() == 1 ? FileDialogStatus::READY : FileDialogStatus::TRUNCATED));

  options.maxRetainedBytes = sizeof(FileDialogListing) + sizeof(FileDialogEntry);
  const auto shortBytes = take(readFileDialogLocations(options, 25));

  CHECK(shortBytes->status == FileDialogStatus::TRUNCATED);
  CHECK(shortBytes->entries.empty());
  options.maxEntries = 0;
  CHECK_FALSE(readFileDialogLocations(options, 26));
  options.maxEntries = 1;
  CHECK_FALSE(readFileDialogLocations(options, 0));
  std::stop_source stop;

  stop.request_stop();
  const auto cancelled = readFileDialogLocations(options, 27, stop.get_token());

  REQUIRE_FALSE(cancelled);
  CHECK(cancelled.error() == AsyncError::CANCELLED);
#ifdef _WIN32
  options.maxRetainedBytes = 2 * 1024 * 1024;
  options.maxPathUnits = 2;
  const auto shortPath = take(readFileDialogLocations(options, 28));

  CHECK(shortPath->status == FileDialogStatus::TRUNCATED);
  CHECK(shortPath->entries.empty());
#endif
}

TEST_CASE("location requests preserve admission generation cancellation and rendered identity") {
  Files files;
  auto scheduler = take(Scheduler::create());
  ManualExecutor executor;
  std::vector<std::shared_ptr<const FileDialogListing>> received;
  auto browser = take(FileDialogBrowser::create(*scheduler, executor, {}, [&](auto value) {
    received.push_back(std::move(value));
  }));

  const auto generation = take(browser->requestLocations());

  CHECK(received.empty());
  executor.finish(0);
  CHECK(received.empty());
  take(scheduler->dispatch());
  REQUIRE(received.size() == 1);
  const auto locations = received.back();

  CHECK(locations->generation == generation);
  CHECK(locations->locations);
  REQUIRE_FALSE(locations->entries.empty());
  executor.reject = true;
  const auto rejected = browser->requestLocations();

  REQUIRE_FALSE(rejected);
  CHECK(rejected.error() == TreeError::WOULD_BLOCK);
  CHECK(browser->listing() == locations);
  executor.reject = false;
  take(browser->request(files.root));
  const auto stale = browser->activate(locations, locations->entries.front().token);

  REQUIRE_FALSE(stale);
  CHECK(stale.error() == TreeError::STALE_NODE);
  executor.finish(1);
  take(scheduler->dispatch());
  CHECK_FALSE(received.back()->locations);
  take(browser->requestLocations());
  executor.finish(2);
  take(browser->cancel());
  take(scheduler->dispatch());
  CHECK(received.size() == 2);
  std::expected<std::uint64_t, TreeError> foreign;
  std::thread thread([&] {
    foreign = browser->requestLocations();
  });

  thread.join();
  REQUIRE_FALSE(foreign);
  CHECK(foreign.error() == TreeError::WRONG_THREAD);
}

TEST_CASE("invalid policies and cancellation have explicit failures") {
  Files files;
  FileDialogOptions options;

  options.maxEntries = 0;

  CHECK_FALSE(readFileDialog(options, files.root, 1));

  options.maxEntries = 10;
  options.suffixes = {"bad-filter"};

  CHECK_FALSE(validFileDialogOptions(options));

  options.suffixes.clear();
  std::stop_source stop;

  stop.request_stop();
  const auto cancelled = readFileDialog(options, files.root, 1, false, false, stop.get_token());

  REQUIRE_FALSE(cancelled);
  CHECK(cancelled.error() == AsyncError::CANCELLED);
}

TEST_CASE("browser delivers only matching generations on UI and rejects rendered stale rows") {
  Files files;
  auto scheduler = take(Scheduler::create());
  ManualExecutor executor;
  std::vector<std::shared_ptr<const FileDialogListing>> received;
  const auto uiThread = std::this_thread::get_id();
  auto browser = take(FileDialogBrowser::create(*scheduler, executor, {}, [&](auto value) {
    CHECK(std::this_thread::get_id() == uiThread);
    received.push_back(std::move(value));
  }));

  CHECK(executor.submitted == 0);
  take(browser->request(files.root));
  executor.finish(0);
  CHECK(received.empty());
  take(scheduler->dispatch());
  REQUIRE(received.size() == 1);
  CHECK(executor.worker != uiThread);

  const auto old = received.back();
  const auto token = old->entries.front().token;
  const auto nextGeneration = take(browser->request(files.root / "empty"));
  const auto stale = browser->activate(old, token);

  REQUIRE_FALSE(stale);
  CHECK(stale.error() == TreeError::STALE_NODE);
  executor.finish(1);
  take(scheduler->dispatch());
  REQUIRE(received.size() == 2);
  CHECK(received.back()->generation == nextGeneration);
  CHECK(received.back()->entries.empty());
  CHECK_FALSE(browser->activate(received.back(), 999));

  executor.reject = true;
  const auto rejected = browser->request(files.root);

  REQUIRE_FALSE(rejected);
  CHECK(rejected.error() == TreeError::WOULD_BLOCK);
  CHECK(browser->listing() == received.back());

  std::expected<std::uint64_t, TreeError> foreign;
  std::thread thread([&] {
    foreign = browser->request(files.root);
  });

  thread.join();
  REQUIRE_FALSE(foreign);
  CHECK(foreign.error() == TreeError::WRONG_THREAD);
}

TEST_CASE("cancel teardown replacement and self-removal suppress late callbacks") {
  Files files;
  auto scheduler = take(Scheduler::create());
  ManualExecutor executor;
  unsigned delivered{};
  auto browser = take(FileDialogBrowser::create(*scheduler, executor, {}, [&](auto) {
    ++delivered;
  }));

  take(browser->request(files.root));
  executor.finish(0); // Published, but not dispatched before cancellation.
  take(browser->cancel());
  take(scheduler->dispatch());
  CHECK(delivered == 0);

  take(browser->request(files.root));
  executor.finish(1);
  take(browser->request(files.root / "empty"));
  take(scheduler->dispatch()); // Older queued completion must not overwrite the new intent.
  CHECK(delivered == 0);
  executor.finish(2);
  take(scheduler->dispatch());
  CHECK(delivered == 1);

  take(browser->request(files.root));
  executor.finish(3);
  browser.reset();
  take(scheduler->dispatch());
  CHECK(delivered == 1);

  std::unique_ptr<FileDialogBrowser> self;

  self = take(FileDialogBrowser::create(*scheduler, executor, {}, [&](auto) {
    self.reset();
    ++delivered;
  }));
  take(self->request(files.root));
  executor.finish(4);
  take(scheduler->dispatch());
  CHECK_FALSE(self);
  CHECK(delivered == 2);
}

TEST_CASE("authoritative native path retains symlink parent semantics") {
  Files files;

  std::filesystem::create_directories(files.root / "local");
  std::filesystem::create_directories(files.root / "target" / "deep");
  std::ofstream(files.root / "target" / "inside.txt") << "original symlink target fixture";
  std::error_code error;

  std::filesystem::create_directory_symlink(files.root / "target" / "deep", files.root / "local" / "link", error);

  if (error) {
    MESSAGE("SKIP symlink identity fixture: directory symlink unavailable: " << error.message());
    return;
  }

  const auto candidate = files.root / "local" / "link" / ".." / "inside.txt";
  const auto nativeStatus = std::filesystem::status(candidate, error);

  if (error || !std::filesystem::is_regular_file(nativeStatus)) {
    MESSAGE("SKIP POSIX symlink/parent traversal: native filesystem does not resolve this spelling to the target");
    CHECK(take(readFileDialog({}, candidate, 1, true))->status == FileDialogStatus::UNAVAILABLE);
    return;
  }

  const auto selected = take(readFileDialog({}, candidate, 1, true));

  REQUIRE(selected->status == FileDialogStatus::SELECTED);
  CHECK(selected->directory == std::filesystem::absolute(candidate));
  CHECK(std::filesystem::equivalent(selected->directory, files.root / "target" / "inside.txt"));
  CHECK_FALSE(std::filesystem::exists(candidate.lexically_normal()));
}
