// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include "../src/runtime/scene_paint.hpp"
#include "support/examples/replay/terminal.hpp"
#include <portals/application.hpp>
#include <portals/canvas.hpp>

#include <cstdlib>
#include <cstring>
#include <iostream>
#include <type_traits>

namespace {
using namespace portals;

void check(bool condition, const char *message) {
  if (!condition) {
    std::cerr << message << '\n';
    std::abort();
  }
}

template <class T, class E> T take(std::expected<T, E> result) {
  check(bool(result), "unexpected component error");

  if constexpr (!std::is_void_v<T>) {
    return std::move(*result);
  }
}

void captureSurfaceCoordinates() {
  auto resources = take(RasterContext::create());
  auto image = take(std::move(take(resources.makeBuffer({4, 4}))).seal());
  const RasterPaintGeometry geometry{{8, 16}, 1, RasterGeometryProvenance::EXPLICIT_OVERRIDE, resources.domainId()};
  auto frame = take(SceneFrame::from({12, 8}, {}, geometry, {1, 1, 1, 1, 1}));
  const auto local = take(CellRect::from({}, {4, 4}));
  const auto surface = take(CellRect::from({2, 1}, {4, 4}));
  const auto ancestor = take(CellRect::from({3, 2}, {2, 2}));
  std::optional<SceneError> error;
  detail::SurfaceScenePaint sink({local, surface, ancestor, true}, frame, error);

  {
    auto temporaryText = take(GraphemeText::from("AB"));
    const RenderCommand text = TextCommand{{1, 1}, temporaryText, local};

    take(sink.submit(std::span<const RenderCommand>(&text, 1)));
  }

  Canvas canvas(sink, local);

  take(canvas.image(image, {0, 0, 32, 64}));

  auto prepared = take(prepareSceneFrame(frame));

  check(!error, "capture unexpectedly failed");
  check(prepared.rasters().size() == 1, "ancestor-clipped raster disappeared");
  const auto &raster = prepared.rasters().front();

  check(raster.destination == CanvasPixelRect{16, 16, 32, 64}, "widget pixel translation changed scaling map");
  check(raster.clip == CanvasPixelRect{24, 32, 16, 32}, "ancestor clip not applied in surface pixels");
  check(raster.cell_clip == ancestor, "surface cell clip lost");
}

void captureTextSurvivesPaint() {
  auto resources = take(RasterContext::create());
  const RasterPaintGeometry geometry{{8, 16}, 1, RasterGeometryProvenance::EXPLICIT_OVERRIDE, resources.domainId()};
  auto frame = take(SceneFrame::from({8, 2}, {}, geometry, {1, 1, 1, 1, 1}));
  const auto local = take(CellRect::from({}, {4, 1}));
  const auto surface = take(CellRect::from({2, 1}, {4, 1}));
  std::optional<SceneError> error;
  detail::SurfaceScenePaint sink({local, surface, surface, true}, frame, error);

  {
    auto text = take(GraphemeText::from("owned"));
    const RenderCommand command = TextCommand{{}, text, local};

    take(sink.submit(std::span<const RenderCommand>(&command, 1)));
  }

  auto prepared = take(prepareSceneFrame(frame));

  check(prepared.cells().at({2, 1})->glyph == "o", "paint retained a dead text borrow");
  check(prepared.cells().at({5, 1})->glyph == "e", "text surface clip changed");
}

// This provider qualifies only our capture fixture. It makes no physical terminal claim.
class CaptureRenderer final : public RasterRenderer {
public:
  std::size_t calls{};
  std::stop_source *requestStop{};

  RasterWriterProfile profile() const noexcept override {
    return {1, 1, true, true, true};
  }

  std::expected<RasterPayload, SceneWriterError> prepare(const RasterCommand &, RasterPreparation &budget,
                                                         std::stop_token) override {
    constexpr std::string_view PAYLOAD = "\x1bPq?\x1b\\";

    if (requestStop) {
      requestStop->request_stop();
    }

    auto buffer = budget.allocateEncoded(PAYLOAD.size());

    if (!buffer) {
      return std::unexpected(buffer.error());
    }

    auto work = budget.spend(PAYLOAD.size());

    if (!work) {
      return std::unexpected(work.error());
    }

    std::memcpy(buffer->bytes().data(), PAYLOAD.data(), PAYLOAD.size());
    ++calls;

    return std::move(*buffer).seal();
  }
};

class ImageProbe final : public Widget {
public:
  explicit ImageProbe(RasterImage image) : image_(std::move(image)), text_(take(GraphemeText::from("caption"))) {
  }

  std::expected<CellSize, TreeError> measure(CellSize available) override {
    return available;
  }

  std::expected<void, TreeError> arrange(CellRect area) override {
    bounds_ = take(CellRect::from({}, area.size()));

    return {};
  }

  std::expected<void, TreeError> paint(PaintContext &context) override {
    Canvas canvas(context, bounds_);
    auto image = canvas.image(image_, {0, 0, 16, 16});

    if (!image) {
      return std::unexpected(TreeError::INVALID_ARGUMENT);
    }

    const RenderCommand command = TextCommand{{0, 2}, text_, bounds_};

    return context.submit(std::span<const RenderCommand>(&command, 1));
  }

private:
  RasterImage image_;
  GraphemeText text_;
  CellRect bounds_ = take(CellRect::from({}, {}));
};

ApplicationOptions rasterOptions(const RasterContext &resources, const std::shared_ptr<CaptureRenderer> &renderer) {
  ApplicationOptions options;
  ApplicationRasterOptions raster;

  raster.renderer = renderer;
  raster.writer.geometry = {{8, 16}, 1, RasterGeometryProvenance::EXPLICIT_OVERRIDE, resources.domainId()};
  raster.writer.profile = renderer->profile();
  raster.writer.limits.max_output_bytes = options.terminal.max_output_bytes;
  raster.writer.output_capacity_bytes = options.terminal.max_output_bytes;
  options.raster = raster;

  return options;
}

void runMixedApplication() {
  auto resources = take(RasterContext::create());
  auto image = take(std::move(take(resources.makeBuffer({4, 4}))).seal());
  auto renderer = std::make_shared<CaptureRenderer>();
  example::ReplayTerminal terminal({}, 100);
  auto app = take(Application::create(rasterOptions(resources, renderer), terminal.clock()));

  take(app->tree().emplace<ImageProbe>(app->root(), image));

  ApplicationScene scene;
  auto stats = take(app->run(scene, terminal));

  check(stats.frames == 1 && terminal.closed, "mixed runner did not finish its owning session");
  check(renderer->calls == 1, "mixed runner did not invoke the configured provider");
  check(terminal.output.find("caption") != std::string::npos, "mixed runner lost cell text");
  check(terminal.output.find("\x1bPq?\x1b\\") != std::string::npos, "mixed runner lost raster output");
}

class ReadyCapture final : public ApplicationReadyTerminal {
public:
  example::ReplayTerminal capture;

  TerminalRead poll(std::stop_token) override {
    TerminalRead result;

    result.status = TerminalStatus::DEADLINE;

    return result;
  }

  std::expected<CellSize, TerminalError> size() const override {
    return capture.size();
  }

  std::expected<void, TerminalError> submit(std::string bytes) override {
    return capture.submit(std::move(bytes));
  }

  TerminalWrite flushReady(std::stop_token stop) override {
    return capture.flush({}, stop);
  }

  std::expected<void, TerminalError> close() noexcept override {
    return capture.close();
  }
};

void runReadyMixedApplication() {
  auto resources = take(RasterContext::create());
  auto image = take(std::move(take(resources.makeBuffer({4, 4}))).seal());
  auto renderer = std::make_shared<CaptureRenderer>();
  ReadyCapture terminal;
  auto app = take(Application::create(rasterOptions(resources, renderer), terminal.capture.clock()));

  take(app->tree().emplace<ImageProbe>(app->root(), image));

  ApplicationScene scene;

  take(app->start(scene, terminal));

  auto step = take(app->step());

  check(step.stats.frames == 1 && renderer->calls == 1, "ready session skipped mixed preparation");
  check(terminal.capture.output.find("caption") != std::string::npos, "ready session lost cell text");
  app->requestStop();

  check(take(app->step()).finished && terminal.capture.closed, "ready mixed session did not close");
}

void rejectUnqualifiedStartup() {
  auto resources = take(RasterContext::create());
  auto renderer = std::make_shared<CaptureRenderer>();
  auto options = rasterOptions(resources, renderer);

  options.raster->writer.output_capacity_bytes = 0;

  auto invalid = Application::create(options);

  check(!invalid && invalid.error().phase == ApplicationPhase::CREATE, "implicit transport capacity was accepted");
  check(renderer->calls == 0, "startup validation called the encoder");
}

void stopDuringPreparation() {
  auto resources = take(RasterContext::create());
  auto image = take(std::move(take(resources.makeBuffer({4, 4}))).seal());
  auto renderer = std::make_shared<CaptureRenderer>();
  std::stop_source stop;
  example::ReplayTerminal terminal({}, 100);
  auto app = take(Application::create(rasterOptions(resources, renderer), terminal.clock()));

  renderer->requestStop = &stop;
  take(app->tree().emplace<ImageProbe>(app->root(), image));

  ApplicationScene scene;
  auto stats = take(app->run(scene, terminal, stop.get_token()));

  check(stats.frames == 0 && terminal.output.empty() && terminal.closed,
        "cancelled preparation must stop cleanly without submitting partial output");
}
} // namespace

int main() {
  captureSurfaceCoordinates();
  captureTextSurvivesPaint();
  runMixedApplication();
  runReadyMixedApplication();
  rejectUnqualifiedStartup();
  stopDuringPreparation();
}
