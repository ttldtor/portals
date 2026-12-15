// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "../src/widgets/document_view_state.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <doctest.h>
#include <expected>
#include <functional>
#include <iostream>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <portals/application.hpp>
#include <portals/background.hpp>
#include <portals/code_language.hpp>
#include <portals/document_encoding.hpp>
#include <portals/document_source.hpp>
#include <portals/document_view.hpp>
#include <portals/managed.hpp>
#include <portals/render.hpp>
#include <portals/style_pss.hpp>
#include <portals/ui.hpp>
#include <portals/ui_document_view.hpp>
#include <portals/ui_style.hpp>
#include <portals/worker_storage.hpp>
#include <source_location>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace {
using namespace portals;

constexpr auto TEST_TIMEOUT = std::chrono::milliseconds(5000);
constexpr RgbColor KEYWORD_COLOR{0xaa, 0x01, 0x02};
constexpr RgbColor NUMBER_COLOR{0xbb, 0x03, 0x04};
constexpr RgbColor STRING_COLOR{0xcc, 0x05, 0x06};
constexpr RgbColor COMMENT_COLOR{0xdd, 0x07, 0x08};

thread_local bool currentThreadIsLongJob = false;

template <class T, class E>
T take(std::expected<T, E> value, std::source_location origin = std::source_location::current()) {
  INFO("checked call line ", origin.line());
  REQUIRE(value.has_value());
  if constexpr (!std::is_void_v<T>)
    return std::move(*value);
}

SourceError errorCode(const DocumentError &error) noexcept {
  return error.code;
}

std::string utf16LeWithBom(std::u32string_view text) {
  std::string bytes;
  bytes.push_back(static_cast<char>(0xff));
  bytes.push_back(static_cast<char>(0xfe));
  const auto appendUnit = [&](std::uint16_t unit) {
    bytes.push_back(static_cast<char>(unit & 0xffU));
    bytes.push_back(static_cast<char>((unit >> 8) & 0xffU));
  };
  for (const auto value : text) {
    const auto code = static_cast<std::uint32_t>(value);
    if (code <= 0xffffU) {
      appendUnit(static_cast<std::uint16_t>(code));
    } else {
      const auto offset = code - 0x10000U;
      appendUnit(static_cast<std::uint16_t>(0xd800U + (offset >> 10)));
      appendUnit(static_cast<std::uint16_t>(0xdc00U + (offset & 0x3ffU)));
    }
  }
  return bytes;
}

struct LongGate {
  std::mutex mutex;
  std::condition_variable_any cv;
  bool open{};
  bool claimed{};
  std::atomic<bool> entered{};
  std::atomic<bool> stopped{};
};

class SyntheticProvider final : public ByteDocumentProvider, public std::enable_shared_from_this<SyntheticProvider> {
public:
  struct Snapshot {
    std::uint64_t revision{};
    std::shared_ptr<const std::string> bytes;
  };

  explicit SyntheticProvider(std::string text, std::uint64_t revision = 1) : uiThread_(std::this_thread::get_id()) {
    REQUIRE(revision != 0);
    snapshot_.revision = revision;
    snapshot_.bytes = std::make_shared<const std::string>(std::move(text));
  }

  ByteDocumentCapabilities capabilities() const noexcept override {
    return ByteDocumentCapabilities{
      .seekable = true, .immutable = false, .readSessions = true, .independentReadSessions = true};
  }

  std::expected<ByteDocumentMetadata, DocumentError> metadata(std::stop_token stop) override {
    if (stop.stop_requested())
      return std::unexpected(DocumentError{SourceError::CANCELLED, {}, {}});
    if (std::this_thread::get_id() == uiThread_)
      ++uiMetadataCalls_;
    Snapshot snapshot;
    {
      std::lock_guard lock(mutex_);
      snapshot = snapshot_;
    }
    if (!snapshot.bytes)
      return std::unexpected(DocumentError{SourceError::CLOSED, {}, {}});
    if (stop.stop_requested())
      return std::unexpected(DocumentError{SourceError::CANCELLED, {}, {}});
    ++metadataCalls_;
    return ByteDocumentMetadata{snapshot.revision, static_cast<std::uint64_t>(snapshot.bytes->size())};
  }

  std::expected<ByteReadResult, DocumentError> read(const ByteReadCommand &command, std::span<std::byte> destination,
                                                    std::stop_token stop) override {
    Snapshot snapshot;
    {
      std::lock_guard lock(mutex_);
      snapshot = snapshot_;
    }
    return readSnapshot(snapshot, command, destination, stop);
  }

  std::expected<std::unique_ptr<ByteDocumentReadSession>, DocumentError>
  openReadSession(std::stop_token stop) override {
    if (stop.stop_requested())
      return std::unexpected(DocumentError{SourceError::CANCELLED, {}, {}});
    Snapshot snapshot;
    {
      std::lock_guard lock(mutex_);
      snapshot = snapshot_;
    }
    if (!snapshot.bytes)
      return std::unexpected(DocumentError{SourceError::CLOSED, {}, {}});
    if (stop.stop_requested())
      return std::unexpected(DocumentError{SourceError::CANCELLED, {}, {}});
    ++sessionOpens_;
    try {
      auto session = std::make_unique<ReadSession>(
        shared_from_this(), snapshot,
        ByteDocumentMetadata{snapshot.revision, static_cast<std::uint64_t>(snapshot.bytes->size())});
      return std::unique_ptr<ByteDocumentReadSession>(std::move(session));
    } catch (const std::bad_alloc &) {
      return std::unexpected(DocumentError{SourceError::NO_MEMORY, {}, {}});
    }
  }

  void setContent(std::string bytes, std::uint64_t revision) {
    REQUIRE(revision != 0);
    auto replacement = std::make_shared<const std::string>(std::move(bytes));
    std::lock_guard lock(mutex_);
    snapshot_.revision = revision;
    snapshot_.bytes = std::move(replacement);
  }

  std::string bytes() const {
    std::lock_guard lock(mutex_);
    return snapshot_.bytes ? *snapshot_.bytes : std::string{};
  }

  std::uint64_t revision() const {
    std::lock_guard lock(mutex_);
    return snapshot_.revision;
  }

  std::uint64_t extent() const {
    std::lock_guard lock(mutex_);
    return snapshot_.bytes ? static_cast<std::uint64_t>(snapshot_.bytes->size()) : 0;
  }

  void armLongGate() {
    std::lock_guard lock(gateMutex_);
    gate_ = std::make_shared<LongGate>();
  }

  void releaseLongGate() {
    std::shared_ptr<LongGate> gate;
    {
      std::lock_guard lock(gateMutex_);
      gate = gate_;
    }
    if (!gate)
      return;
    std::lock_guard lock(gate->mutex);
    gate->open = true;
    gate->cv.notify_all();
  }

  bool longGateEntered() const {
    const auto gate = gateSnapshot();
    return gate && gate->entered.load();
  }

  bool longGateStopped() const {
    const auto gate = gateSnapshot();
    return gate && gate->stopped.load();
  }

  bool waitLongEntered(std::chrono::milliseconds timeout = TEST_TIMEOUT) const {
    const auto gate = gateSnapshot();
    if (!gate)
      return false;
    std::unique_lock lock(gate->mutex);
    return gate->cv.wait_for(lock, timeout, [&] {
      return gate->entered.load();
    });
  }

  bool waitLongStopped(std::chrono::milliseconds timeout = TEST_TIMEOUT) const {
    const auto gate = gateSnapshot();
    if (!gate)
      return false;
    std::unique_lock lock(gate->mutex);
    return gate->cv.wait_for(lock, timeout, [&] {
      return gate->stopped.load();
    });
  }

  void setFailLongReadsWouldBlock(bool fail) noexcept {
    failLongReadsWouldBlock_.store(fail);
  }

  std::size_t metadataCalls() const noexcept {
    return metadataCalls_.load();
  }

  std::size_t readCalls() const noexcept {
    return readCalls_.load();
  }

  std::size_t sessionOpens() const noexcept {
    return sessionOpens_.load();
  }

  std::size_t sessionSeals() const noexcept {
    return sessionSeals_.load();
  }

  std::size_t sessionSealRejects() const noexcept {
    return sessionSealRejects_.load();
  }

  std::size_t longSessionSeals() const noexcept {
    return longSessionSeals_.load();
  }

  std::size_t longWouldBlockReads() const noexcept {
    return longWouldBlockReads_.load();
  }

  std::size_t uiMetadataCalls() const noexcept {
    return uiMetadataCalls_.load();
  }

  std::size_t uiReadCalls() const noexcept {
    return uiReadCalls_.load();
  }

private:
  class ReadSession final : public ByteDocumentReadSession {
  public:
    ReadSession(std::shared_ptr<SyntheticProvider> owner, Snapshot snapshot, ByteDocumentMetadata metadata)
        : owner_(std::move(owner)), snapshot_(std::move(snapshot)), metadata_(metadata) {
    }

    ByteDocumentMetadata metadata() const noexcept override {
      return metadata_;
    }

    std::expected<ByteReadResult, DocumentError> read(const ByteReadCommand &command, std::span<std::byte> destination,
                                                      std::stop_token stop) override {
      return owner_->readSnapshot(snapshot_, command, destination, stop);
    }

    std::expected<void, DocumentError> seal(std::stop_token stop) override {
      return owner_->sealSnapshot(snapshot_, stop);
    }

  private:
    std::shared_ptr<SyntheticProvider> owner_;
    Snapshot snapshot_;
    ByteDocumentMetadata metadata_;
  };

  std::shared_ptr<LongGate> gateSnapshot() const {
    std::lock_guard lock(gateMutex_);
    return gate_;
  }

  std::expected<ByteReadResult, DocumentError> readSnapshot(const Snapshot &snapshot, const ByteReadCommand &command,
                                                            std::span<std::byte> destination, std::stop_token stop) {
    if (stop.stop_requested())
      return std::unexpected(DocumentError{SourceError::CANCELLED, {}, {}});
    const bool longJob = currentThreadIsLongJob;
    if (longJob) {
      ++longReadCalls_;
      if (failLongReadsWouldBlock_.load()) {
        ++longWouldBlockReads_;
        return std::unexpected(DocumentError{SourceError::WOULD_BLOCK, {}, {}});
      }
      const auto gate = gateSnapshot();
      if (gate) {
        bool waitHere = false;
        {
          std::lock_guard lock(gate->mutex);
          if (!gate->claimed) {
            gate->claimed = true;
            waitHere = true;
          }
        }
        if (waitHere) {
          std::unique_lock lock(gate->mutex);
          gate->entered.store(true);
          gate->cv.notify_all();
          if (!gate->open && !stop.stop_requested())
            (void)gate->cv.wait(lock, stop, [&] {
              return gate->open;
            });
          if (!gate->open) {
            gate->stopped.store(true);
            gate->cv.notify_all();
            return std::unexpected(DocumentError{SourceError::CANCELLED, {}, {}});
          }
        }
      }
    }
    if (stop.stop_requested())
      return std::unexpected(DocumentError{SourceError::CANCELLED, {}, {}});
    if (std::this_thread::get_id() == uiThread_)
      ++uiReadCalls_;
    if (command.dataRevision != snapshot.revision)
      return std::unexpected(DocumentError{SourceError::REVISION_CHANGED, {}, {}});
    if (!snapshot.bytes)
      return std::unexpected(DocumentError{SourceError::CLOSED, {}, {}});
    if (command.offset > snapshot.bytes->size())
      return std::unexpected(DocumentError{SourceError::INVALID_ARGUMENT, {}, {}});
    const auto offset = static_cast<std::size_t>(command.offset);
    const auto available = snapshot.bytes->size() - offset;
    const auto count = std::min(destination.size(), available);
    if (count != 0)
      std::memcpy(destination.data(), snapshot.bytes->data() + offset, count);
    ++readCalls_;
    bytesRead_ += count;
    if (stop.stop_requested())
      return std::unexpected(DocumentError{SourceError::CANCELLED, {}, {}});
    return ByteReadResult{count, offset + count == snapshot.bytes->size()};
  }

  std::expected<void, DocumentError> sealSnapshot(const Snapshot &snapshot, std::stop_token stop) {
    ++sessionSeals_;
    if (currentThreadIsLongJob)
      ++longSessionSeals_;
    if (stop.stop_requested())
      return std::unexpected(DocumentError{SourceError::CANCELLED, {}, {}});
    Snapshot current;
    {
      std::lock_guard lock(mutex_);
      current = snapshot_;
    }
    if (current.revision != snapshot.revision || current.bytes != snapshot.bytes) {
      ++sessionSealRejects_;
      return std::unexpected(DocumentError{SourceError::REVISION_CHANGED, {}, {}});
    }
    return {};
  }

  mutable std::mutex mutex_;
  Snapshot snapshot_;
  mutable std::mutex gateMutex_;
  std::shared_ptr<LongGate> gate_;
  const std::thread::id uiThread_;
  std::atomic<bool> failLongReadsWouldBlock_{};
  std::atomic<std::size_t> metadataCalls_{};
  std::atomic<std::size_t> readCalls_{};
  std::atomic<std::size_t> sessionOpens_{};
  std::atomic<std::size_t> sessionSeals_{};
  std::atomic<std::size_t> sessionSealRejects_{};
  std::atomic<std::size_t> longSessionSeals_{};
  std::atomic<std::size_t> longReadCalls_{};
  std::atomic<std::size_t> longWouldBlockReads_{};
  std::atomic<std::size_t> bytesRead_{};
  std::atomic<std::size_t> uiMetadataCalls_{};
  std::atomic<std::size_t> uiReadCalls_{};
};

struct JobCounters {
  std::atomic<std::size_t> longSubmissions{};
  std::atomic<std::size_t> interactiveSubmissions{};
  std::atomic<std::size_t> longStopRequests{};
};

class CountingExecutor final : public BackgroundExecutor {
  class ShadowJob final : public BackgroundJob {
  public:
    ShadowJob(std::unique_ptr<BackgroundJob> inner, std::shared_ptr<JobCounters> counters)
        : BackgroundJob(inner->workClass()), inner_(std::move(inner)), counters_(std::move(counters)) {
    }

    void run(std::stop_token stop) noexcept override {
      const bool wasLong = inner_ && inner_->workClass() == BackgroundWorkClass::LONG_RUNNING;
      const bool previous = currentThreadIsLongJob;
      currentThreadIsLongJob = wasLong;

      struct Restore {
        bool previous;

        ~Restore() {
          currentThreadIsLongJob = previous;
        }
      } restore{previous};

      std::stop_callback forward(stop, [this, wasLong]() noexcept {
        if (wasLong)
          ++counters_->longStopRequests;
        if (inner_)
          inner_->requestStop();
      });
      if (inner_)
        inner_->run(stop);
    }

    std::expected<void, AsyncError> publish() override {
      if (stopToken().stop_requested()) {
        if (inner_)
          inner_->requestStop();
        return std::unexpected(AsyncError::CANCELLED);
      }
      if (!inner_)
        return std::unexpected(AsyncError::CANCELLED);
      return inner_->publish();
    }

    std::unique_ptr<BackgroundJob> releaseInner() noexcept {
      return std::move(inner_);
    }

  private:
    std::unique_ptr<BackgroundJob> inner_;
    std::shared_ptr<JobCounters> counters_;
  };

public:
  explicit CountingExecutor(BackgroundPool &pool) : pool_(pool) {
  }

  std::expected<BackgroundTicket, BackgroundError> submit(std::unique_ptr<BackgroundJob> &job) override {
    if (!job)
      return pool_.submit(job);
    const auto workClass = job->workClass();
    auto inner = std::move(job);
    std::unique_ptr<BackgroundJob> wrapped;
    try {
      wrapped = std::make_unique<ShadowJob>(std::move(inner), counters_);
    } catch (const std::bad_alloc &) {
      job = std::move(inner);
      return std::unexpected(BackgroundError::NO_MEMORY);
    }
    auto ticket = pool_.submit(wrapped);
    if (!ticket) {
      if (wrapped) {
        auto &shadow = static_cast<ShadowJob &>(*wrapped);
        job = shadow.releaseInner();
      }
      return std::unexpected(ticket.error());
    }
    if (workClass == BackgroundWorkClass::LONG_RUNNING)
      ++counters_->longSubmissions;
    else
      ++counters_->interactiveSubmissions;
    return ticket;
  }

  bool supportsWorkClass(BackgroundWorkClass workClass) const noexcept override {
    return pool_.supportsWorkClass(workClass);
  }

  void service() noexcept override {
    pool_.service();
  }

  std::uint64_t capacityEpoch() const noexcept override {
    return pool_.capacityEpoch();
  }

  BackgroundWorkerStorage *workerStorage() noexcept override {
    return pool_.workerStorage();
  }

  const JobCounters &counters() const noexcept {
    return *counters_;
  }

private:
  BackgroundPool &pool_;
  std::shared_ptr<JobCounters> counters_ = std::make_shared<JobCounters>();
};

class PaintSink final : public PaintContext {
public:
  struct Draw {
    std::string bytes;
    CellPoint origin;
    CellRect clip;
    CellStyle style;
    std::size_t first{};
    std::size_t count{};
  };

  std::vector<Draw> texts;

  std::expected<void, TreeError> submit(std::span<const RenderCommand> commands) override {
    for (const auto &command : commands) {
      if (const auto *text = std::get_if<TextCommand>(&command)) {
        const auto graphemes = text->text.graphemes();
        const auto first = text->firstGrapheme;
        REQUIRE(first <= graphemes.size());
        REQUIRE((text->graphemeCount == std::numeric_limits<std::size_t>::max() ||
                 text->graphemeCount <= graphemes.size() - first));
        // TextCommand's default count is SIZE_MAX: render all remaining graphemes.
        const auto count = std::min(text->graphemeCount, graphemes.size() - first);
        const auto begin = count ? graphemes[first].byte_begin : 0;
        const auto end = count ? graphemes[first + count - 1].byte_end : 0;
        texts.push_back({std::string(text->text.bytes().substr(begin, end - begin)), text->origin, text->clip,
                         text->style, first, count});
      }
    }
    return {};
  }

  bool hasColorWithText(RgbColor color, std::string_view needle) const {
    return std::any_of(texts.begin(), texts.end(), [&](const Draw &draw) {
      return draw.style.foreground == color && draw.bytes.find(needle) != std::string::npos;
    });
  }

  bool sawText(std::string_view needle) const {
    return std::any_of(texts.begin(), texts.end(), [&](const Draw &draw) {
      return draw.bytes.find(needle) != std::string::npos;
    });
  }
};

struct Fixture {
  std::shared_ptr<SyntheticProvider> provider;
  std::unique_ptr<BackgroundPool> pool;
  std::unique_ptr<CountingExecutor> executor;
  SchedulerTime now{};
  std::unique_ptr<Application> app;
  std::unique_ptr<ManagedScene> scene;
  ui::Ref<DocumentView> reference;
  Node<DocumentView> node;
  CellSize size{80, 25};
  bool joined{};

  Fixture(std::shared_ptr<SyntheticProvider> source, std::shared_ptr<SourceBudget> budget, DocumentViewConfig config,
          CellSize viewport = {80, 25}, std::size_t workers = 2)
      : provider(std::move(source)), size(viewport) {
    REQUIRE(provider);
    REQUIRE(budget);
    pool = take(BackgroundPool::create({.workers = workers}));
    executor = std::make_unique<CountingExecutor>(*pool);
    ApplicationOptions applicationOptions;
    applicationOptions.backgroundExecutor = executor.get();
    app = take(Application::create(applicationOptions, {[](void *context) noexcept {
                                                          return *static_cast<SchedulerTime *>(context);
                                                        },
                                                        &now}));
    scene = take(ManagedScene::create(*app));
    auto descriptor = ui::document(provider, std::move(budget));
    node = take(ui::mount(*scene, ui::viewer(reference, std::move(descriptor), config)));
    take(scene->focus(node));
    take(app->router().setPointerCaptureCapabilities({true, true, true}));
  }

  ~Fixture() {
    closeSceneAndJoin();
    pool.reset();
  }

  void closeSceneAndJoin() {
    if (joined)
      return;
    if (scene) {
      (void)scene->close();
      scene.reset();
    }
    reference = {};
    if (pool) {
      (void)waitCondition([&] {
        const auto stats = pool->workerStorage()->stats();
        return stats.slots == 0 && stats.chargedBytes == 0;
      });
      pool->requestStop();
      if (provider)
        provider->releaseLongGate();
      pool->join();
    }
    app.reset();
    joined = true;
  }

  void pump() {
    take(app->scheduler().dispatch());
    executor->service();
    take(scene->afterDispatch(*app));
    executor->service();
    take(scene->prepare(*app, size));
    const auto bounds = take(CellRect::from({}, size));
    for (unsigned pass = 0; pass < 3; ++pass) {
      take(app->tree().consumeFrameRequest());
      std::optional<LayoutSnapshot> layout;
      take(app->tree().frame([&] {
        take(layoutTree(app->tree(), app->root(), bounds, bounds));
        layout.emplace(take(LayoutSnapshot::capture(app->tree(), app->root(), LayoutSnapshotProfile::GEOMETRY)));
      }));
      take(scene->prepareViews(*app, *layout));
      if (take(app->tree().consumeFrameRequest()) != Invalidation::LAYOUT)
        break;
    }
    take(scene->completedLayout(*app));
  }

  template <class Predicate> bool waitUntil(Predicate done, std::chrono::milliseconds timeout = TEST_TIMEOUT) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    for (;;) {
      if (done())
        return true;
      if (std::chrono::steady_clock::now() >= deadline) {
        const auto status = reference.status();
        const auto currentFrame = frame();
        const auto currentOverlay = overlay();
        if (status)
          std::cerr << "UI wait timeout: accuracy=" << static_cast<int>(status->syntaxAccuracy)
                    << " highlighting=" << static_cast<int>(status->highlighting)
                    << " refining=" << status->sourceHighlighting
                    << " error=" << (status->error ? static_cast<int>(status->error->code) : -1)
                    << " codeError=" << (status->highlightError ? static_cast<int>(status->highlightError->code) : -1)
                    << " frameAccuracy=" << (currentFrame ? static_cast<int>(currentFrame->status.syntaxAccuracy) : -1)
                    << " overlayAccuracy=" << (currentOverlay ? static_cast<int>(currentOverlay->accuracy) : -1)
                    << " sameBase=" << (currentOverlay && currentOverlay->base == currentFrame)
                    << " longGate=" << provider->longGateEntered() << '\n';
        return false;
      }
      pump();
      if (done())
        return true;
      std::this_thread::yield();
      if (done())
        return true;
      if (std::chrono::steady_clock::now() >= deadline) {
        const auto status = reference.status();
        const auto currentFrame = frame();
        const auto currentOverlay = overlay();
        if (status)
          std::cerr << "UI wait timeout: accuracy=" << static_cast<int>(status->syntaxAccuracy)
                    << " highlighting=" << static_cast<int>(status->highlighting)
                    << " refining=" << status->sourceHighlighting
                    << " error=" << (status->error ? static_cast<int>(status->error->code) : -1)
                    << " codeError=" << (status->highlightError ? static_cast<int>(status->highlightError->code) : -1)
                    << " frameAccuracy=" << (currentFrame ? static_cast<int>(currentFrame->status.syntaxAccuracy) : -1)
                    << " overlayAccuracy=" << (currentOverlay ? static_cast<int>(currentOverlay->accuracy) : -1)
                    << " sameBase=" << (currentOverlay && currentOverlay->base == currentFrame)
                    << " longGate=" << provider->longGateEntered() << '\n';
        return false;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }

  static bool waitCondition(const std::function<bool()> &done, std::chrono::milliseconds timeout = TEST_TIMEOUT) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    for (;;) {
      if (done())
        return true;
      if (std::chrono::steady_clock::now() >= deadline)
        return false;
      std::this_thread::yield();
      if (done())
        return true;
      if (std::chrono::steady_clock::now() >= deadline)
        return false;
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }

  std::shared_ptr<const detail::DocumentPreparedFrame> frame() {
    std::shared_ptr<const detail::DocumentPreparedFrame> result;
    take(app->tree().read(node, [&](const DocumentView &widget) {
      result = detail::DocumentViewAccess::state(widget).frame;
    }));
    return result;
  }

  std::shared_ptr<const detail::DocumentCodeFrame> overlay() {
    std::shared_ptr<const detail::DocumentCodeFrame> result;
    take(app->tree().read(node, [&](const DocumentView &widget) {
      result = detail::DocumentViewAccess::state(widget).code.frame;
    }));
    return result;
  }

  PaintSink paint() {
    PaintSink sink;
    take(app->tree().frame([&] {
      take(app->tree().paint(node, sink));
    }));
    return sink;
  }
};

std::optional<DocumentViewStatus> statusOf(Fixture &fixture) {
  auto status = fixture.reference.status();
  if (!status)
    return std::nullopt;
  return *status;
}

DocumentViewStatus requireStatus(Fixture &fixture) {
  return take(fixture.reference.status());
}

bool overlayHasRole(const std::shared_ptr<const detail::DocumentCodeFrame> &overlay, std::string_view role) {
  if (!overlay)
    return false;
  return std::any_of(overlay->rows.begin(), overlay->rows.end(), [&](const auto &row) {
    return std::any_of(row.begin(), row.end(), [&](const detail::DocumentCodeRun &run) {
      return run.role == role;
    });
  });
}

bool overlayAllRolesSyntax(const std::shared_ptr<const detail::DocumentCodeFrame> &overlay) {
  if (!overlay)
    return false;
  for (const auto &row : overlay->rows) {
    for (const auto &run : row) {
      if (!run.role.starts_with("syntax."))
        return false;
    }
  }
  return true;
}

void applyPalette(Fixture &fixture) {
  take(fixture.scene->theme(take(parsePss("DocumentView{role-keyword-foreground:#AA0102;role-number-foreground:#BB0304;"
                                          "role-string-foreground:#CC0506;role-comment-foreground:#DD0708;}"))));
}

DocumentCodeSyntaxOptions codeOptions(const char *language) {
  const auto *profile = findCodeLanguage(language);
  REQUIRE(profile != nullptr);
  DocumentCodeSyntaxOptions options;
  options.language = profile;
  return options;
}

DocumentViewConfig codeConfig(const char *language = "d") {
  DocumentViewConfig config;
  config.codeSyntax.emplace(codeOptions(language));
  config.syntax = DocumentSyntaxPolicy::AUTO;
  return config;
}

void checkBaseline(const std::shared_ptr<SourceBudget> &budget, const SourceBudgetUsage &baseline) {
  const auto usage = budget->usage();
  CHECK(usage.bytes == baseline.bytes);
  CHECK(usage.pages == baseline.pages);
  CHECK(usage.work == baseline.work);
  CHECK(usage.consumers == baseline.consumers);
}

std::string dDocument() {
  std::string text = "return \"Ж🙂\";\n/+ outer /+ nested +/ back +/\nint answer = 42;\n";
  for (int row = 0; row < 30; ++row)
    text += "int trailing_" + std::to_string(row) + " = " + std::to_string(row) + ";\n";
  return text;
}
} // namespace

TEST_CASE("AUTO preview from two-worker pool survives gated LONG refinement and applies exact to current frame") {
  auto *profile = findCodeLanguage("d");
  REQUIRE(profile != nullptr);
  auto budget = take(SourceBudget::create());
  CHECK(budget->options().maxBytes == 8 * 1024 * 1024);
  const auto baseline = budget->usage();
  auto provider = std::make_shared<SyntheticProvider>(dDocument());
  provider->armLongGate();
  {
    Fixture fixture(provider, budget, codeConfig());
    applyPalette(fixture);

    REQUIRE(fixture.waitUntil([&] {
      const auto status = statusOf(fixture);
      const auto frame = fixture.frame();
      const auto overlay = fixture.overlay();
      return status && frame && overlay && provider->longGateEntered() && status->codeLanguage == "d" &&
             status->syntaxAccuracy == DocumentSyntaxAccuracy::PREVIEW &&
             status->highlighting == DocumentSyntaxState::PREVIEW && status->sourceHighlighting && !status->error &&
             !status->highlightError && overlay->base == frame &&
             overlay->accuracy == DocumentSyntaxAccuracy::PREVIEW &&
             fixture.executor->counters().longSubmissions.load() == 1 &&
             fixture.executor->counters().longStopRequests.load() == 0;
    }));
    const auto initialFrame = fixture.frame();
    const auto initialOverlay = fixture.overlay();
    REQUIRE(initialFrame);
    REQUIRE(initialOverlay);
    CHECK(overlayHasRole(initialOverlay, "syntax.keyword"));
    CHECK(overlayHasRole(initialOverlay, "syntax.string"));
    CHECK(overlayHasRole(initialOverlay, "syntax.number"));
    CHECK(overlayHasRole(initialOverlay, "syntax.comment"));
    CHECK(overlayAllRolesSyntax(initialOverlay));
    CHECK(initialFrame->status.byteExtent == provider->extent());
    CHECK(initialFrame->codeMaps.size() <= 80U * 26U);
    CHECK_FALSE(initialFrame->codeMaps.empty());

    const auto previewPaint = fixture.paint();
    CHECK(previewPaint.hasColorWithText(KEYWORD_COLOR, "return"));
    CHECK(previewPaint.hasColorWithText(STRING_COLOR, "Ж🙂"));
    CHECK(previewPaint.hasColorWithText(COMMENT_COLOR, "/+ outer"));
    CHECK(previewPaint.hasColorWithText(NUMBER_COLOR, "42"));
    CHECK(provider->uiMetadataCalls() == 0);
    CHECK(provider->uiReadCalls() == 0);

    const auto beforeNavigation = requireStatus(fixture).byteOffset;
    take(fixture.reference.scrollRows(2));
    REQUIRE(fixture.waitUntil([&] {
      const auto status = statusOf(fixture);
      return status && status->byteOffset > beforeNavigation && !status->preparing && !status->error;
    }));
    CHECK(fixture.executor->counters().longSubmissions.load() == 1);
    CHECK(fixture.executor->counters().longStopRequests.load() == 0);
    CHECK_FALSE(provider->longGateStopped());

    const auto initialWidth = initialFrame->viewport.width;
    fixture.size = {100, 25};
    REQUIRE(fixture.waitUntil([&] {
      const auto status = statusOf(fixture);
      const auto frame = fixture.frame();
      return status && frame && !status->preparing && !status->error && frame->viewport.width > initialWidth &&
             frame->columns.count == 1;
    }));
    CHECK(requireStatus(fixture).effectiveColumnCount == 1);

    take(fixture.reference.setColumns(2));
    REQUIRE(fixture.waitUntil([&] {
      const auto status = statusOf(fixture);
      const auto frame = fixture.frame();
      return status && frame && !status->preparing && !status->error && frame->columns.count == 2 &&
             status->effectiveColumnCount == 2;
    }));
    CHECK(requireStatus(fixture).effectiveColumnCount == 2);
    CHECK(fixture.frame()->columns.count == 2);
    REQUIRE(fixture.waitUntil([&] {
      const auto frame = fixture.frame();
      const auto overlay = fixture.overlay();
      return frame && overlay && overlay->base == frame;
    }));
    const auto secondColumnLeft = fixture.frame()->columns.width + fixture.frame()->columns.gap;
    const auto spreadPaint = fixture.paint();
    CHECK(std::any_of(spreadPaint.texts.begin(), spreadPaint.texts.end(), [&](const PaintSink::Draw &draw) {
      return draw.clip.origin().x >= secondColumnLeft && draw.style.foreground == KEYWORD_COLOR &&
             draw.bytes.find("int") != std::string::npos;
    }));
    CHECK(fixture.executor->counters().longSubmissions.load() == 1);

    fixture.size = {40, 25};
    REQUIRE(fixture.waitUntil([&] {
      const auto status = statusOf(fixture);
      const auto frame = fixture.frame();
      const auto overlay = fixture.overlay();
      return status && frame && overlay && overlay->base == frame && !status->preparing && !status->error &&
             frame->columns.count == 1 && status->effectiveColumnCount == 1;
    }));
    const auto narrowFrame = fixture.frame();
    const auto narrowOverlay = fixture.overlay();
    REQUIRE(narrowFrame);
    REQUIRE(narrowOverlay);
    CHECK(narrowFrame->viewport.width != initialFrame->viewport.width);
    CHECK(narrowFrame->columns.count == 1);
    CHECK(requireStatus(fixture).sourceHighlighting);
    CHECK_FALSE(provider->longGateStopped());
    CHECK(fixture.executor->counters().longSubmissions.load() == 1);
    CHECK(fixture.executor->counters().longStopRequests.load() == 0);
    CHECK(narrowOverlay->base == narrowFrame);
    CHECK(narrowOverlay->accuracy == DocumentSyntaxAccuracy::PREVIEW);
    const auto narrowPaint = fixture.paint();
    CHECK(narrowPaint.sawText("int"));
    CHECK(narrowPaint.sawText("trailing_"));
    CHECK(provider->bytes() == dDocument());
    CHECK(narrowFrame->status.byteExtent == provider->extent());
    for (const auto anchor : narrowFrame->anchors)
      CHECK(anchor <= provider->extent());
    for (const auto &map : narrowFrame->codeMaps) {
      CHECK(map.sourceBegin < map.sourceEnd);
      CHECK(map.sourceEnd <= provider->extent());
    }

    provider->releaseLongGate();
    REQUIRE(fixture.waitUntil([&] {
      const auto status = statusOf(fixture);
      const auto frame = fixture.frame();
      const auto overlay = fixture.overlay();
      return status && frame && overlay && status->codeLanguage == "d" &&
             status->syntaxAccuracy == DocumentSyntaxAccuracy::EXACT &&
             status->highlighting == DocumentSyntaxState::READY && !status->sourceHighlighting && !status->error &&
             !status->highlightError && overlay->base == frame && overlay->accuracy == DocumentSyntaxAccuracy::EXACT;
    }));
    // The full job completed at the scrolled viewport. Reuse its exact artifact
    // after returning to the first line, where every lexical role is visible.
    take(fixture.reference.seekByte(0));
    REQUIRE(fixture.waitUntil([&] {
      const auto status = statusOf(fixture);
      const auto frame = fixture.frame();
      const auto overlay = fixture.overlay();
      return status && frame && overlay && status->byteOffset == 0 && !status->preparing && overlay->base == frame &&
             overlay->accuracy == DocumentSyntaxAccuracy::EXACT;
    }));
    const auto exactFrame = fixture.frame();
    const auto exactOverlay = fixture.overlay();
    REQUIRE(exactFrame);
    REQUIRE(exactOverlay);
    CHECK(exactOverlay->base == exactFrame);
    CHECK(exactFrame->columns.count == 1);
    CHECK(exactFrame->viewport.width == narrowFrame->viewport.width);
    CHECK(exactFrame->status.byteExtent == provider->extent());
    CHECK(overlayHasRole(exactOverlay, "syntax.keyword"));
    CHECK(overlayHasRole(exactOverlay, "syntax.string"));
    CHECK(overlayHasRole(exactOverlay, "syntax.number"));
    CHECK(overlayHasRole(exactOverlay, "syntax.comment"));
    CHECK(overlayAllRolesSyntax(exactOverlay));
    CHECK(fixture.executor->counters().longSubmissions.load() == 1);

    const auto metadataBeforePaint = provider->metadataCalls();
    const auto readsBeforePaint = provider->readCalls();
    const auto opensBeforePaint = provider->sessionOpens();
    const auto exactPaint = fixture.paint();
    CHECK(provider->metadataCalls() == metadataBeforePaint);
    CHECK(provider->readCalls() == readsBeforePaint);
    CHECK(provider->sessionOpens() == opensBeforePaint);
    CHECK(provider->uiMetadataCalls() == 0);
    CHECK(provider->uiReadCalls() == 0);
    CHECK(exactPaint.hasColorWithText(KEYWORD_COLOR, "return"));
    CHECK(exactPaint.hasColorWithText(STRING_COLOR, "Ж🙂"));
    CHECK(exactPaint.hasColorWithText(COMMENT_COLOR, "/+ outer"));
    CHECK(exactPaint.hasColorWithText(NUMBER_COLOR, "42"));
    CHECK(provider->bytes() == dDocument());

    fixture.closeSceneAndJoin();
    CHECK(fixture.pool->workerStorage()->stats().chargedBytes == 0);
    CHECK(fixture.pool->workerStorage()->stats().slots == 0);
  }
  checkBaseline(budget, baseline);
}

TEST_CASE("stale source revision seal rejection cannot apply an old exact overlay after refresh") {
  auto budget = take(SourceBudget::create());
  const auto baseline = budget->usage();
  auto provider = std::make_shared<SyntheticProvider>("return 42;\n");
  provider->armLongGate();
  {
    Fixture fixture(provider, budget, codeConfig());
    REQUIRE(fixture.waitUntil([&] {
      const auto status = statusOf(fixture);
      const auto overlay = fixture.overlay();
      return status && overlay && provider->longGateEntered() &&
             status->syntaxAccuracy == DocumentSyntaxAccuracy::PREVIEW &&
             overlay->accuracy == DocumentSyntaxAccuracy::PREVIEW;
    }));

    provider->setContent("return 7;\n// fresh revision\n", 2);
    provider->releaseLongGate();
    REQUIRE(fixture.waitUntil([&] {
      const auto status = statusOf(fixture);
      return provider->sessionSealRejects() > 0 && status && !status->sourceHighlighting &&
             status->syntaxAccuracy != DocumentSyntaxAccuracy::EXACT;
    }));
    take(fixture.reference.refresh());
    REQUIRE(fixture.waitUntil([&] {
      const auto status = statusOf(fixture);
      const auto frame = fixture.frame();
      const auto overlay = fixture.overlay();
      return status && frame && overlay && status->codeLanguage == "d" &&
             status->syntaxAccuracy == DocumentSyntaxAccuracy::EXACT &&
             status->highlighting == DocumentSyntaxState::READY && !status->sourceHighlighting && !status->error &&
             !status->highlightError && overlay->base == frame && overlay->accuracy == DocumentSyntaxAccuracy::EXACT &&
             frame->status.revision.dataRevision == 2;
    }));
    const auto status = requireStatus(fixture);
    CHECK(status.codeLanguage == "d");
    CHECK(status.syntaxAccuracy == DocumentSyntaxAccuracy::EXACT);
    CHECK_FALSE(status.sourceHighlighting);
    CHECK_FALSE(status.error);
    CHECK_FALSE(status.highlightError);
    const auto frame = fixture.frame();
    REQUIRE(frame);
    CHECK(frame->status.byteExtent == provider->extent());
    const auto paintSink = fixture.paint();
    CHECK(paintSink.sawText("fresh revision"));
    CHECK_FALSE(paintSink.sawText("return 42"));
    CHECK(provider->bytes() == "return 7;\n// fresh revision\n");

    fixture.closeSceneAndJoin();
  }
  checkBaseline(budget, baseline);
}

TEST_CASE("profile replacement cancels an old gated source job without poisoning the new profile") {
  auto budget = take(SourceBudget::create());
  const auto baseline = budget->usage();
  auto provider = std::make_shared<SyntheticProvider>("let answer = 42;\n");
  provider->armLongGate();
  {
    Fixture fixture(provider, budget, codeConfig("d"));
    REQUIRE(fixture.waitUntil([&] {
      const auto status = statusOf(fixture);
      const auto overlay = fixture.overlay();
      return status && overlay && provider->longGateEntered() && status->codeLanguage == "d" &&
             status->syntaxAccuracy == DocumentSyntaxAccuracy::PREVIEW &&
             overlay->accuracy == DocumentSyntaxAccuracy::PREVIEW;
    }));

    take(setDocumentCodeSyntax(*fixture.scene, fixture.node, codeOptions("fsharp")));
    REQUIRE(fixture.waitUntil([&] {
      const auto status = statusOf(fixture);
      const auto frame = fixture.frame();
      const auto overlay = fixture.overlay();
      return status && frame && overlay && status->codeLanguage == "fsharp" &&
             status->syntaxAccuracy == DocumentSyntaxAccuracy::EXACT &&
             status->highlighting == DocumentSyntaxState::READY && !status->sourceHighlighting && !status->error &&
             !status->highlightError && overlay->base == frame && overlay->accuracy == DocumentSyntaxAccuracy::EXACT &&
             overlayHasRole(overlay, "syntax.keyword");
    }));
    CHECK(requireStatus(fixture).codeLanguage == "fsharp");
    CHECK(fixture.executor->counters().longSubmissions.load() >= 2);
    CHECK(provider->longGateStopped());
    CHECK(provider->bytes() == "let answer = 42;\n");
    const auto overlay = fixture.overlay();
    REQUIRE(overlay);
    CHECK(overlayHasRole(overlay, "syntax.keyword"));
    CHECK(overlayHasRole(overlay, "syntax.number"));

    fixture.closeSceneAndJoin();
  }
  checkBaseline(budget, baseline);
}

TEST_CASE("UTF16 replacement with BOM reaches exact roles with original raw extent and intervals") {
  auto budget = take(SourceBudget::create());
  const auto baseline = budget->usage();
  const std::u32string text = U"return \"\u0416\U0001F642\";\n/+ outer /+ nested +/ back +/\n42\n";
  const auto utf16 = utf16LeWithBom(text);
  auto provider = std::make_shared<SyntheticProvider>("return 1;\n");
  provider->armLongGate();
  {
    Fixture fixture(provider, budget, codeConfig("d"));
    applyPalette(fixture);
    REQUIRE(fixture.waitUntil([&] {
      const auto status = statusOf(fixture);
      const auto overlay = fixture.overlay();
      return status && overlay && provider->longGateEntered() &&
             status->syntaxAccuracy == DocumentSyntaxAccuracy::PREVIEW;
    }));

    provider->setContent(utf16, 2);
    take(setDocumentEncoding(*fixture.scene, fixture.node, DocumentEncoding::UTF16LE));
    take(fixture.reference.refresh());
    provider->releaseLongGate();
    REQUIRE(fixture.waitUntil([&] {
      const auto status = statusOf(fixture);
      const auto frame = fixture.frame();
      const auto overlay = fixture.overlay();
      return status && frame && overlay && status->codeLanguage == "d" &&
             status->syntaxAccuracy == DocumentSyntaxAccuracy::EXACT && !status->sourceHighlighting && !status->error &&
             !status->highlightError && overlay->base == frame && overlay->accuracy == DocumentSyntaxAccuracy::EXACT &&
             frame->codeEncoding == DocumentEncoding::UTF16LE && frame->status.byteExtent == utf16.size();
    }));
    const auto frame = fixture.frame();
    REQUIRE(frame);
    CHECK(frame->status.byteExtent == utf16.size());
    CHECK(frame->codeEncoding == DocumentEncoding::UTF16LE);
    REQUIRE_FALSE(frame->codeMaps.empty());
    CHECK(frame->codeMaps.front().sourceBegin >= 2);
    for (const auto &map : frame->codeMaps) {
      CHECK(map.sourceBegin < map.sourceEnd);
      CHECK(map.sourceEnd <= utf16.size());
    }
    const auto overlay = fixture.overlay();
    REQUIRE(overlay);
    CHECK(overlayHasRole(overlay, "syntax.keyword"));
    CHECK(overlayHasRole(overlay, "syntax.string"));
    CHECK(overlayHasRole(overlay, "syntax.comment"));
    CHECK(overlayHasRole(overlay, "syntax.number"));
    const auto paintSink = fixture.paint();
    CHECK(paintSink.sawText("Ж🙂"));
    CHECK(paintSink.hasColorWithText(STRING_COLOR, "Ж🙂"));
    CHECK(provider->uiMetadataCalls() == 0);
    CHECK(provider->uiReadCalls() == 0);

    fixture.closeSceneAndJoin();
  }
  checkBaseline(budget, baseline);
}

TEST_CASE("single-worker pool keeps AUTO preview readable and reports typed LONG UNSUPPORTED") {
  auto budget = take(SourceBudget::create());
  const auto baseline = budget->usage();
  auto provider = std::make_shared<SyntheticProvider>(dDocument());
  {
    Fixture fixture(provider, budget, codeConfig(), {80, 25}, 1);
    REQUIRE_FALSE(fixture.pool->supportsWorkClass(BackgroundWorkClass::LONG_RUNNING));
    REQUIRE(fixture.pool->supportsWorkClass(BackgroundWorkClass::INTERACTIVE));
    applyPalette(fixture);
    REQUIRE(fixture.waitUntil([&] {
      const auto status = statusOf(fixture);
      const auto overlay = fixture.overlay();
      return status && overlay && status->codeLanguage == "d" && !status->sourceHighlighting &&
             status->syntaxAccuracy == DocumentSyntaxAccuracy::PREVIEW &&
             status->highlighting == DocumentSyntaxState::PREVIEW && status->highlightError &&
             errorCode(*status->highlightError) == SourceError::UNSUPPORTED && !status->error && !status->preparing &&
             overlay->accuracy == DocumentSyntaxAccuracy::PREVIEW;
    }));
    CHECK(fixture.executor->counters().longSubmissions.load() == 0);
    const auto status = requireStatus(fixture);
    CHECK(status.codeLanguage == "d");
    CHECK(status.highlightError);
    CHECK(errorCode(*status.highlightError) == SourceError::UNSUPPORTED);
    CHECK_FALSE(status.error);
    CHECK_FALSE(status.sourceHighlighting);
    const auto paintSink = fixture.paint();
    CHECK(paintSink.hasColorWithText(KEYWORD_COLOR, "return"));
    CHECK(paintSink.hasColorWithText(STRING_COLOR, "Ж🙂"));
    CHECK(paintSink.hasColorWithText(NUMBER_COLOR, "42"));
    CHECK(paintSink.hasColorWithText(COMMENT_COLOR, "/+ outer"));
    CHECK(provider->uiMetadataCalls() == 0);
    CHECK(provider->uiReadCalls() == 0);

    const auto before = requireStatus(fixture).byteOffset;
    take(fixture.reference.scrollRows(2));
    REQUIRE(fixture.waitUntil([&] {
      const auto current = statusOf(fixture);
      return current && current->byteOffset > before && !current->preparing && !current->error;
    }));
    CHECK(fixture.executor->counters().longSubmissions.load() == 0);
    const auto afterScroll = fixture.paint();
    CHECK(afterScroll.sawText("trailing_"));

    fixture.closeSceneAndJoin();
    CHECK(fixture.pool->workerStorage()->stats().chargedBytes == 0);
    CHECK(fixture.pool->workerStorage()->stats().slots == 0);
  }
  checkBaseline(budget, baseline);
}

TEST_CASE("closing a node while LONG is gated cancels stop-aware work and retires all heavy storage") {
  auto budget = take(SourceBudget::create());
  const auto baseline = budget->usage();
  auto provider = std::make_shared<SyntheticProvider>(dDocument());
  provider->armLongGate();
  {
    Fixture fixture(provider, budget, codeConfig());
    REQUIRE(fixture.waitUntil([&] {
      const auto status = statusOf(fixture);
      const auto overlay = fixture.overlay();
      return status && overlay && provider->longGateEntered() &&
             status->syntaxAccuracy == DocumentSyntaxAccuracy::PREVIEW && status->sourceHighlighting;
    }));
    CHECK(provider->uiMetadataCalls() == 0);
    CHECK(provider->uiReadCalls() == 0);

    take(fixture.scene->close());
    fixture.scene.reset();
    fixture.reference = {};
    REQUIRE(provider->waitLongStopped(TEST_TIMEOUT));
    REQUIRE(Fixture::waitCondition([&] {
      const auto stats = fixture.pool->workerStorage()->stats();
      return stats.slots == 0 && stats.chargedBytes == 0;
    }));
    const auto drained = fixture.pool->workerStorage()->stats();
    CHECK(drained.slots == 0);
    CHECK(drained.chargedBytes == 0);
    CHECK(provider->longSessionSeals() == 0);

    fixture.closeSceneAndJoin();
    CHECK(fixture.pool->workerStorage()->stats().slots == 0);
    CHECK(fixture.pool->workerStorage()->stats().chargedBytes == 0);
  }
  checkBaseline(budget, baseline);
}

TEST_CASE("built exact worker artifact retires on worker drain before join without UI heavy destruction") {
  auto budget = take(SourceBudget::create());
  const auto baseline = budget->usage();
  auto provider = std::make_shared<SyntheticProvider>("return 42;\n");
  {
    Fixture fixture(provider, budget, codeConfig());
    REQUIRE(fixture.waitUntil([&] {
      const auto status = statusOf(fixture);
      const auto stats = fixture.pool->workerStorage()->stats();
      return status && status->syntaxAccuracy == DocumentSyntaxAccuracy::EXACT && stats.chargedBytes > 0 &&
             stats.slots > 0;
    }));
    const auto peak = fixture.pool->workerStorage()->stats();
    CHECK(peak.chargedBytes > 0);
    CHECK(peak.slots > 0);
    take(fixture.scene->close());
    fixture.scene.reset();
    fixture.reference = {};
    REQUIRE(Fixture::waitCondition([&] {
      const auto stats = fixture.pool->workerStorage()->stats();
      return stats.slots == 0 && stats.chargedBytes == 0;
    }));
    CHECK(fixture.pool->workerStorage()->stats().slots == 0);
    CHECK(fixture.pool->workerStorage()->stats().chargedBytes == 0);
    CHECK(provider->uiMetadataCalls() == 0);
    CHECK(provider->uiReadCalls() == 0);

    fixture.closeSceneAndJoin();
  }
  checkBaseline(budget, baseline);
}

TEST_CASE("code policy admission failure is atomic and preserves accepted plain frame") {
  auto budget = take(SourceBudget::create());
  const auto baseline = budget->usage();
  auto provider = std::make_shared<SyntheticProvider>("plain readable body\n");
  {
    Fixture fixture(provider, budget, {});
    REQUIRE(fixture.waitUntil([&] {
      const auto status = statusOf(fixture);
      const auto frame = fixture.frame();
      return status && frame && !status->preparing && !status->error && !status->sourceHighlighting &&
             status->syntaxAccuracy == DocumentSyntaxAccuracy::NONE;
    }));
    const auto plainFrame = fixture.frame();
    REQUIRE(plainFrame);
    CHECK(fixture.overlay() == nullptr);
    const auto plainPaint = fixture.paint();
    CHECK(plainPaint.sawText("plain readable body"));

    const auto freeBytes = budget->options().maxBytes - budget->usage().bytes;
    REQUIRE(freeBytes > 1024);
    auto pressure = take(budget->reserve({freeBytes - 1024, 0, 0, 0}));
    const auto options = codeOptions("d");
    const auto rejected = setDocumentCodeSyntax(*fixture.scene, fixture.node, options);
    REQUIRE_FALSE(rejected.has_value());
    CHECK(rejected.error().source.has_value());
    CHECK(*rejected.error().source == SourceError::WOULD_BLOCK);
    const auto *cause = std::get_if<TreeError>(&rejected.error().cause);
    REQUIRE(cause != nullptr);
    CHECK(*cause == TreeError::WOULD_BLOCK);
    const auto retainedStatus = requireStatus(fixture);
    CHECK(retainedStatus.codeLanguage.empty());
    CHECK_FALSE(retainedStatus.sourceHighlighting);
    CHECK(retainedStatus.syntaxAccuracy == DocumentSyntaxAccuracy::NONE);
    CHECK_FALSE(retainedStatus.error);
    CHECK_FALSE(retainedStatus.highlightError);
    CHECK(fixture.frame() == plainFrame);
    CHECK(fixture.overlay() == nullptr);
    CHECK(fixture.executor->counters().longSubmissions.load() == 0);
    pressure = {};
    CHECK(fixture.paint().sawText("plain readable body"));

    take(setDocumentCodeSyntax(*fixture.scene, fixture.node, options));
    REQUIRE(fixture.waitUntil([&] {
      const auto status = statusOf(fixture);
      const auto overlay = fixture.overlay();
      return status && overlay && status->codeLanguage == "d" &&
             status->syntaxAccuracy == DocumentSyntaxAccuracy::EXACT && !status->sourceHighlighting && !status->error &&
             !status->highlightError && overlay->accuracy == DocumentSyntaxAccuracy::EXACT;
    }));
    CHECK(provider->bytes() == "plain readable body\n");
    CHECK(provider->uiMetadataCalls() == 0);
    CHECK(provider->uiReadCalls() == 0);
    fixture.closeSceneAndJoin();
  }
  checkBaseline(budget, baseline);
}

TEST_CASE("nondemand provider WOULD_BLOCK does not busy retry until explicit refresh") {
  auto budget = take(SourceBudget::create());
  const auto baseline = budget->usage();
  auto provider = std::make_shared<SyntheticProvider>(dDocument());
  provider->setFailLongReadsWouldBlock(true);
  {
    Fixture fixture(provider, budget, codeConfig());
    applyPalette(fixture);
    REQUIRE(fixture.waitUntil([&] {
      const auto status = statusOf(fixture);
      const auto overlay = fixture.overlay();
      return status && overlay && status->codeLanguage == "d" && !status->sourceHighlighting &&
             status->syntaxAccuracy == DocumentSyntaxAccuracy::PREVIEW &&
             status->highlighting == DocumentSyntaxState::PREVIEW && status->highlightError &&
             errorCode(*status->highlightError) == SourceError::WOULD_BLOCK && !status->error && !status->preparing &&
             provider->longWouldBlockReads() > 0 && fixture.executor->counters().longSubmissions.load() == 1;
    }));
    const auto failedLongSubmissions = fixture.executor->counters().longSubmissions.load();
    const auto failedWouldBlockReads = provider->longWouldBlockReads();
    CHECK(failedLongSubmissions == 1);
    CHECK(fixture.paint().hasColorWithText(KEYWORD_COLOR, "return"));

    const auto beforeResizeStatus = requireStatus(fixture);
    const auto beforeResizeWidth = fixture.frame()->viewport.width;
    take(fixture.reference.scrollRows(2));
    REQUIRE(fixture.waitUntil([&] {
      const auto status = statusOf(fixture);
      return status && status->byteOffset > beforeResizeStatus.byteOffset && !status->preparing && !status->error &&
             status->syntaxAccuracy == DocumentSyntaxAccuracy::PREVIEW;
    }));
    fixture.size = {72, 20};
    REQUIRE(fixture.waitUntil([&] {
      const auto status = statusOf(fixture);
      const auto frame = fixture.frame();
      return status && frame && frame->viewport.width < beforeResizeWidth && !status->preparing && !status->error &&
             status->syntaxAccuracy == DocumentSyntaxAccuracy::PREVIEW;
    }));
    CHECK(fixture.executor->counters().longSubmissions.load() == failedLongSubmissions);
    CHECK(provider->longWouldBlockReads() == failedWouldBlockReads);

    provider->setFailLongReadsWouldBlock(false);
    take(fixture.reference.refresh());
    REQUIRE(fixture.waitUntil([&] {
      const auto status = statusOf(fixture);
      const auto frame = fixture.frame();
      const auto overlay = fixture.overlay();
      return status && frame && overlay && status->codeLanguage == "d" &&
             status->syntaxAccuracy == DocumentSyntaxAccuracy::EXACT &&
             status->highlighting == DocumentSyntaxState::READY && !status->sourceHighlighting && !status->error &&
             !status->highlightError && overlay->base == frame && overlay->accuracy == DocumentSyntaxAccuracy::EXACT;
    }));
    CHECK(fixture.executor->counters().longSubmissions.load() == failedLongSubmissions + 1);
    CHECK(provider->longWouldBlockReads() == failedWouldBlockReads);
    CHECK(provider->uiMetadataCalls() == 0);
    CHECK(provider->uiReadCalls() == 0);

    fixture.closeSceneAndJoin();
  }
  checkBaseline(budget, baseline);
}

TEST_CASE("native EXACT colors remain painted over an accepted local preview overlay") {
  auto budget = take(SourceBudget::create({.maxBytes = 32 * 1024 * 1024}));
  const auto baseline = budget->usage();
  auto provider = std::make_shared<SyntheticProvider>("SELECT 42;\n");
  provider->armLongGate();
  DocumentViewConfig config = codeConfig("d");
  config.language = DocumentLanguage::POSTGRESQL_LEXICAL;
  {
    Fixture fixture(provider, budget, config);
    applyPalette(fixture);
    REQUIRE(fixture.waitUntil([&] {
      const auto status = statusOf(fixture);
      const auto frame = fixture.frame();
      const auto overlay = fixture.overlay();
      return status && frame && overlay && provider->longGateEntered() && status->codeLanguage == "d" &&
             status->syntaxAccuracy == DocumentSyntaxAccuracy::EXACT && status->sourceHighlighting &&
             overlay->accuracy == DocumentSyntaxAccuracy::PREVIEW && overlay->base == frame && frame->text &&
             frame->status.syntaxAccuracy == DocumentSyntaxAccuracy::EXACT;
    }));
    const auto frame = fixture.frame();
    const auto overlay = fixture.overlay();
    REQUIRE(frame);
    REQUIRE(overlay);
    CHECK(overlay->base == frame);
    CHECK(overlay->accuracy == DocumentSyntaxAccuracy::PREVIEW);
    CHECK(overlayHasRole(overlay, "syntax.number"));
    const auto paintSink = fixture.paint();
    CHECK(paintSink.hasColorWithText(KEYWORD_COLOR, "SELECT"));
    CHECK(paintSink.hasColorWithText(NUMBER_COLOR, "42"));
    CHECK(provider->uiMetadataCalls() == 0);
    CHECK(provider->uiReadCalls() == 0);

    provider->releaseLongGate();
    fixture.closeSceneAndJoin();
  }
  checkBaseline(budget, baseline);
}
