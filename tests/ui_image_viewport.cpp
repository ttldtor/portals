// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "../src/widgets/image_viewport_state.hpp"
#include "image_viewport_fixture.hpp"
#include <portals/layout_snapshot.hpp>
#include <portals/scene_writer.hpp>
#include <portals/ui.hpp>
#include <thread>
#include <vector>
using namespace image_viewport_test;

namespace {
class Executor final : public BackgroundExecutor {
public:
  std::shared_ptr<BackgroundJob> job;
  std::uint64_t epoch{};

  std::expected<BackgroundTicket, BackgroundError> submit(std::unique_ptr<BackgroundJob> &input) override {
    if (job)
      return std::unexpected(BackgroundError::WOULD_BLOCK);
    job = std::move(input);
    return BackgroundTicket(job);
  }

  void service() noexcept override {
  }

  std::uint64_t capacityEpoch() const noexcept override {
    return epoch;
  }

  void runOne() {
    auto running = std::exchange(job, {});
    if (!running)
      return;
    std::expected<void, AsyncError> result;
    std::thread worker([&] {
      running->run(running->stopToken());
      result = running->publish();
    });
    worker.join();
    CHECK((result || result.error() == AsyncError::CANCELLED || result.error() == AsyncError::CLOSED));
    ++epoch;
  }
};

class Renderer final : public RasterRenderer {
public:
  RasterWriterProfile profile() const noexcept override {
    return {1, 1, true, true, true, true};
  }

  std::expected<RasterPayload, SceneWriterError> prepare(const RasterCommand &, RasterPreparation &,
                                                         std::stop_token) override {
    return std::unexpected(SceneWriterError{SceneWriterErrorKind::PREPARATION_FAILED});
  }
};

struct Fixture {
  SourceFixture source;
  Executor executor;
  std::unique_ptr<Application> app;
  std::unique_ptr<ManagedScene> scene;
  ui::Ref<ImageViewport> reference;
  ui::Ref<Button> other;
  Node<ImageViewport> node;
  CellSize size{9, 7};
  unsigned errors{};

  explicit Fixture(CanvasPixelSize units = {1, 2}) {
    ApplicationOptions options;
    options.backgroundExecutor = &executor;
    options.raster.emplace();
    options.raster->renderer = std::make_shared<Renderer>();
    options.raster->writer.geometry = {units, 1, RasterGeometryProvenance::EXPLICIT_OVERRIDE,
                                       source.images->domainId()};
    options.raster->writer.profile = options.raster->renderer->profile();
    options.raster->writer.limits.max_output_bytes = options.terminal.max_output_bytes;
    options.raster->writer.output_capacity_bytes = options.terminal.max_output_bytes;
    app = take(Application::create(options));
    scene = take(ManagedScene::create(*app));
    ImageViewportConfig config;
    config.initial.mode = ImageViewportMode::ACTUAL_SIZE;
    take(ui::mount(*scene, ui::vbox(ui::imageViewport(reference, source.source, 1, config).flex(1),
                                    ui::button(other, "Other").onClick([] {
                                    }))));
    node = reference.node();
    take(scene->focus(node));
    take(scene->onError([this](const ManagedDiagnostic &) {
      ++errors;
    }));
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
    if (!scene->usesPreparedLayout())
      return;
    auto bounds = take(CellRect::from({}, size));
    for (unsigned pass = 0; pass != 3; ++pass) {
      take(app->tree().consumeFrameRequest());
      std::optional<LayoutSnapshot> snapshot;
      take(app->tree().frame([&] {
        take(layoutTree(app->tree(), app->root(), bounds, bounds));
        snapshot = take(scene->usesGeometrySnapshot()
                          ? LayoutSnapshot::capture(app->tree(), app->root(), LayoutSnapshotProfile::GEOMETRY)
                          : LayoutSnapshot::capture(app->tree(), app->root()));
      }));
      take(scene->prepareViews(*app, *snapshot));
      if (take(app->tree().consumeFrameRequest()) != Invalidation::LAYOUT)
        break;
    }
  }

  void settle() {
    for (unsigned turn = 0; turn != 8; ++turn) {
      pump();
      executor.runOne();
    }
    pump();
  }

  ImageViewportStatus status() {
    return take(imageViewportStatus(app->tree(), node));
  }

  std::shared_ptr<const ImageViewportFrame> frame() {
    std::shared_ptr<const ImageViewportFrame> result;
    take(app->tree().read(node, [&](const ImageViewport &view) {
      result = detail::ImageViewportAccess::state(view).frame;
    }));
    return result;
  }

  void input(InputEvent event) {
    if (!take(scene->input(*app, event)))
      take(app->router().dispatch(event));
  }
};

class Capture final : public PaintContext, public RasterPaintContext {
public:
  explicit Capture(RasterPaintGeometry value) : metrics(value) {
  }

  RasterPaintGeometry metrics;
  std::vector<RasterCommand> images;
  bool focus{};

  std::expected<void, TreeError> submit(std::span<const RenderCommand> commands) override {
    for (const auto &command : commands)
      if (const auto *text = std::get_if<TextCommand>(&command))
        focus |= text->text.bytes() == ">";
    return {};
  }

  RasterPaintContext *rasterPaint() noexcept override {
    return this;
  }

  RasterPaintGeometry geometry() const noexcept override {
    return metrics;
  }

  std::expected<void, RasterError> submit(RasterCommand command) override {
    images.push_back(std::move(command));
    return {};
  }
};

void paint(Fixture &f, Capture &capture) {
  take(f.app->tree().frame([&] {
    take(f.app->tree().paint(f.node, capture));
  }));
}
} // namespace

TEST_CASE("standalone viewport opts into both real native layout gates and pointer profile") {
  Fixture f;
  CHECK(f.source.input->metadataCalls == 0);
  CHECK(f.scene->usesPreparedLayout());
  CHECK(f.scene->usesGeometrySnapshot());
  CHECK(f.scene->requiresPointerMotion());
  f.settle();
  REQUIRE(f.frame());
  CHECK_FALSE(f.status().preparing);
  const auto before = f.source.input->metadataCalls.load();
  Capture capture(*f.app->rasterGeometry());
  paint(f, capture);
  REQUIRE(capture.images.size() == 1);
  CHECK(capture.focus);
  CHECK(f.source.input->metadataCalls == before);
  CHECK(capture.images[0].image.id() == f.frame()->tile.id());
}

TEST_CASE("viewport arrows and wheel pan pixels not pages and reverse immediately at bottom") {
  Fixture f;
  f.settle();
  REQUIRE(f.status().committed);
  f.input(KeyEvent{.key = InputKey::DOWN});
  f.settle();
  CHECK(f.status().committed->pan.y == 2);
  f.input(KeyEvent{.key = InputKey::UP});
  f.settle();
  CHECK(f.status().committed->pan.y == 0);
  take(setImageViewportPan(*f.scene, f.node, {0, std::numeric_limits<std::int64_t>::max()}));
  f.settle();
  const auto bottom = f.status().committed->pan.y;
  CHECK(f.status().committed->atBottom);
  f.input(KeyEvent{.key = InputKey::DOWN});
  f.input(KeyEvent{.key = InputKey::DOWN});
  f.input(KeyEvent{.key = InputKey::UP});
  f.settle();
  CHECK(f.status().committed->pan.y == bottom - 2);
  CHECK(f.status().requestedResource == f.source.source->resource());
}

TEST_CASE("viewport Tab focus remains visible and free zoom functions clamp configured bounds") {
  Fixture f;
  f.settle();
  f.input(KeyEvent{.key = InputKey::TAB});
  CHECK(take(f.app->router().focused()) == Node<Widget>(f.other.node()));
  f.input(KeyEvent{.key = InputKey::TAB, .modifiers = {.shift = true}});
  CHECK(take(f.app->router().focused()) == Node<Widget>(f.node));
  take(setImageViewportZoom(*f.scene, f.node, 100000));
  CHECK(f.status().requested.zoomPercent == 800);
  f.settle();
  CHECK(f.frame()->request.settings.zoomPercent == 800);
  take(setImageViewportZoom(*f.scene, f.node, 1));
  CHECK(f.status().requested.zoomPercent == 25);
}

TEST_CASE("viewport coalesces stale pending intents and preserves normalized center on resize") {
  Fixture f;
  f.settle();
  take(setImageViewportPan(*f.scene, f.node, {500, 700}));
  f.settle();
  const auto anchor = f.status().committed->anchor;
  f.size = {13, 9};
  f.settle();
  REQUIRE(f.status().committed);
  CHECK(std::abs(f.status().committed->anchor.x - anchor.x) <= 1.0 / 2000);
  CHECK(std::abs(f.status().committed->anchor.y - anchor.y) <= 1.0 / 3000);
  take(setImageViewportPan(*f.scene, f.node, {0, 20}));
  f.pump();
  REQUIRE(f.executor.job);
  take(setImageViewportPan(*f.scene, f.node, {0, 40}));
  f.pump();
  f.executor.runOne();
  f.settle();
  CHECK(f.status().committed->pan.y == 40);
}

TEST_CASE("same source failure retains last good frame without retry spin") {
  Fixture f;
  f.settle();
  const auto old = f.frame();
  f.source.input->fault = Fault::FAILED;
  take(setImageViewportPan(*f.scene, f.node, {0, 20}));
  f.settle();
  REQUIRE(f.status().error);
  CHECK(f.status().error == SourceError::IO_ERROR);
  CHECK(f.frame() == old);
  const auto calls = f.source.input->sampleCalls.load();
  for (unsigned turn = 0; turn != 5; ++turn)
    f.pump();
  CHECK(f.source.input->sampleCalls == calls);
  Capture capture(*f.app->rasterGeometry());
  paint(f, capture);
  CHECK(capture.images.size() == 1);
}

TEST_CASE("new page identity never paints an old page while replacement fails") {
  Fixture f;
  f.settle();
  auto replacement = provider(f.source.root, f.source.images);
  replacement->fault = Fault::FAILED;
  auto source = take(ImageViewportSource::create(replacement, f.source.root, f.source.images->domainId()));
  take(setImageViewportSource(*f.scene, f.node, source));
  CHECK(f.status().requestedResource == source->resource());
  CHECK(f.status().committedResource == f.source.source->resource());
  Capture immediate(*f.app->rasterGeometry());
  paint(f, immediate);
  CHECK(immediate.images.empty());
  f.settle();
  REQUIRE(f.status().error);
  Capture failed(*f.app->rasterGeometry());
  paint(f, failed);
  CHECK(failed.images.empty());
  CHECK(f.status().committedResource != f.status().requestedResource);
}

TEST_CASE("hidden and removed image views cancel without joining or new source work") {
  Fixture f;
  f.pump();
  REQUIRE(f.executor.job);
  take(f.app->tree().setVisible(f.node, false));
  f.pump();
  const auto before = f.source.input->metadataCalls.load();
  f.executor.runOne();
  f.pump();
  CHECK(f.source.input->metadataCalls == before);
  take(f.app->tree().setVisible(f.node, true));
  f.settle();
  REQUIRE(f.frame());
  take(f.scene->remove(f.node));
  f.executor.runOne();
  take(f.app->scheduler().dispatch());
  take(f.scene->afterDispatch(*f.app));
  CHECK_FALSE(imageViewportStatus(f.app->tree(), f.node));
}

TEST_CASE("requested pan stays distinct from committed clamp and same-page revision failure stays readable") {
  Fixture f;
  f.settle();
  take(setImageViewportPan(*f.scene, f.node, {0, std::numeric_limits<std::int64_t>::max()}));
  f.settle();
  CHECK(f.status().requested.pan.y == std::numeric_limits<std::int64_t>::max());
  REQUIRE(f.status().committed);
  CHECK(f.status().committed->atBottom);
  CHECK(f.status().committed->pan.y < std::numeric_limits<std::int64_t>::max());
  const auto previous = f.frame();
  take(setImageViewportSource(*f.scene, f.node, f.source.source, 2));
  f.settle();
  CHECK(f.status().requestedRevision == 2);
  CHECK(f.status().committedRevision == 1);
  CHECK(f.status().error == SourceError::REVISION_CHANGED);
  CHECK(f.frame() == previous);
  Capture capture(*f.app->rasterGeometry());
  paint(f, capture);
  CHECK(capture.images.size() == 1);
}

TEST_CASE("image drag uses existing capture and source-pixel movement without page changes") {
  Fixture f;
  f.settle();
  take(f.app->router().setPointerCaptureCapabilities({true, true, true}));
  f.input(MouseInputEvent{.column = 3, .row = 3, .button = MouseButton::LEFT, .action = MouseAction::PRESS});
  f.input(MouseInputEvent{.column = 3, .row = 2, .button = MouseButton::LEFT, .action = MouseAction::MOVE});
  f.settle();
  CHECK(f.status().committed->pan.y == 2);
  f.input(MouseInputEvent{.column = 3, .row = 2, .button = MouseButton::LEFT, .action = MouseAction::RELEASE});
  CHECK(f.status().requestedResource == f.source.source->resource());
}

TEST_CASE("image error observer may retire the low-level view without post-callback node access") {
  Fixture f;
  f.settle();
  take(f.scene->onError([&](const ManagedDiagnostic &) {
    take(f.app->tree().remove(f.node));
  }));
  f.source.input->fault = Fault::FAILED;
  take(setImageViewportPan(*f.scene, f.node, {0, 20}));
  f.settle();
  CHECK_FALSE(imageViewportStatus(f.app->tree(), f.node));
}

TEST_CASE("retiring viewport does not join a running provider or destroy its source early") {
  Fixture f;
  std::mutex mutex;
  std::condition_variable ready;
  bool entered{}, release{};
  f.source.input->metadataHook = [&] {
    if (f.source.input->metadataCalls != 1)
      return;
    std::unique_lock lock(mutex);
    entered = true;
    ready.notify_all();
    (void)ready.wait_for(lock, std::chrono::seconds(4), [&] {
      return release;
    });
  };
  f.pump();
  auto running = std::exchange(f.executor.job, {});
  REQUIRE(running);
  std::weak_ptr<ImageViewportSource> source = f.source.source;
  auto finished = std::async(std::launch::async, [running] {
    running->run(running->stopToken());
    return running->publish();
  });
  {
    std::unique_lock lock(mutex);
    REQUIRE(ready.wait_for(lock, std::chrono::seconds(1), [&] {
      return entered;
    }));
  }
  take(f.scene->remove(f.node));
  f.source.source.reset();
  CHECK_FALSE(source.expired());
  CHECK(finished.wait_for(std::chrono::milliseconds(0)) == std::future_status::timeout);
  {
    std::lock_guard lock(mutex);
    release = true;
  }
  ready.notify_all();
  auto outcome = finished.get();
  CHECK((!outcome && (outcome.error() == AsyncError::CANCELLED || outcome.error() == AsyncError::CLOSED)));
  running.reset();
  CHECK(source.expired());
}

TEST_CASE("image intent reports pending before a layout or worker dispatch") {
  Fixture f;
  f.settle();
  const auto original = f.frame();
  REQUIRE(original);
  CHECK_FALSE(f.status().preparing);

  take(setImageViewportPan(*f.scene, f.node, {0, 2}));
  CHECK(f.status().preparing);
  CHECK(f.frame() == original);
  take(f.scene->afterDispatch(*f.app));
  CHECK(f.status().preparing);
  CHECK(f.frame() == original);
  f.settle();
  CHECK_FALSE(f.status().preparing);
  CHECK(f.status().committed->pan.y == 2);

  take(setImageViewportZoom(*f.scene, f.node, 125));
  CHECK(f.status().preparing);
  f.settle();
  CHECK_FALSE(f.status().preparing);
}

TEST_CASE("zoom preserved origin survives retry and the next one-pixel arrow") {
  Fixture f({1, 1});
  f.size = {101, 101};
  f.settle();
  take(setImageViewportPan(*f.scene, f.node, {100, 100}));
  f.settle();
  CHECK(f.status().committed->pan.y == 100);

  take(setImageViewportZoom(*f.scene, f.node, 200));
  f.settle();
  CHECK(f.status().committed->pan.y == 250);
  CHECK(f.status().requested.pan.y == 100);

  take(retryImageViewport(*f.scene, f.node));
  f.settle();
  CHECK(f.status().committed->pan.y == 250);
  CHECK(f.status().requested.pan.y == 100);

  f.input(KeyEvent{.key = InputKey::DOWN});
  f.settle();
  CHECK(f.status().committed->pan.y == 251);
  f.input(KeyEvent{.key = InputKey::UP});
  f.settle();
  CHECK(f.status().committed->pan.y == 250);
}

TEST_CASE("resize and explicit anchor retain effective origin before relative pan") {
  Fixture f({1, 1});
  f.size = {101, 101};
  f.settle();
  take(setImageViewportPan(*f.scene, f.node, {300, 500}));
  f.settle();

  f.size = {121, 81};
  f.settle();
  CHECK(f.status().committed->pan.y == 510);
  CHECK(f.status().requested.pan.y == 500);
  take(panImageViewport(*f.scene, f.node, {0, 1}));
  f.settle();
  CHECK(f.status().committed->pan.y == 511);

  take(setImageViewportAnchor(*f.scene, f.node, {0.4, 0.6}));
  f.settle();
  CHECK(f.status().committed->pan.y == 1760);
  take(retryImageViewport(*f.scene, f.node));
  f.settle();
  CHECK(f.status().committed->pan.y == 1760);
  take(panImageViewport(*f.scene, f.node, {0, 2}));
  f.settle();
  CHECK(f.status().committed->pan.y == 1762);

  take(setImageViewportPan(*f.scene, f.node, {0, 37}));
  f.settle();
  CHECK(f.status().requested.pan.y == 37);
  CHECK(f.status().committed->pan.y == 37);
  take(retryImageViewport(*f.scene, f.node));
  f.settle();
  CHECK(f.status().committed->pan.y == 37);
}

TEST_CASE("pending relative pan coalesces from the center-preserved effective point") {
  Fixture f({1, 1});
  f.size = {101, 101};
  f.settle();
  take(setImageViewportPan(*f.scene, f.node, {0, 100}));
  f.settle();
  take(setImageViewportZoom(*f.scene, f.node, 200));
  f.settle();
  CHECK(f.status().committed->pan.y == 250);

  take(panImageViewport(*f.scene, f.node, {0, 1}));
  f.pump();
  REQUIRE(f.executor.job);
  take(panImageViewport(*f.scene, f.node, {0, 2}));
  take(panImageViewport(*f.scene, f.node, {0, 3}));
  f.pump();
  f.executor.runOne();
  f.settle();
  CHECK(f.status().committed->pan.y == 256);

  take(setImageViewportPan(*f.scene, f.node, {0, 80}));
  take(setImageViewportZoom(*f.scene, f.node, 100));
  f.settle();
  CHECK(f.status().requested.pan.y == 80);
  CHECK(f.status().committed->pan.y == 15);
}

TEST_CASE("resize preserves an admitted pending pan rather than the older committed origin") {
  Fixture f({1, 1});
  f.size = {101, 101};
  f.settle();
  take(setImageViewportZoom(*f.scene, f.node, 200));
  f.settle();

  take(setImageViewportPan(*f.scene, f.node, {0, 100}));
  f.pump();
  REQUIRE(f.executor.job);
  f.size = {101, 81};
  f.pump();
  f.executor.runOne();
  f.settle();
  CHECK(f.status().requested.pan.y == 100);
  CHECK(f.status().committed->pan.y == 110);
  take(panImageViewport(*f.scene, f.node, {0, 1}));
  f.settle();
  CHECK(f.status().committed->pan.y == 111);
}
