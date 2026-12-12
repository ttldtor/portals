// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include "../src/runtime/scene_paint.hpp"
#include "support/examples/replay/terminal.hpp"
#include "support/vt_oracle.hpp"
#include <portals/application.hpp>
#include <portals/canvas.hpp>
#include <portals/style.hpp>

#include <array>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <source_location>
#include <string_view>
#include <type_traits>

namespace {
using namespace portals;

void check(bool condition, const char *message) {
  if (!condition) {
    std::cerr << message << '\n';
    std::abort();
  }
}

template <class E> void printError(const E &error) {
  if constexpr (std::same_as<E, TreeError>) {
    std::cerr << " TreeError=" << static_cast<int>(error);
  } else if constexpr (std::is_enum_v<E>) {
    std::cerr << " enum=" << static_cast<int>(error);
  } else if constexpr (std::same_as<E, ApplicationError>) {
    std::cerr << " ApplicationPhase=" << static_cast<int>(error.phase) << " cause=" << error.cause.index();
    std::visit(
      [](const auto &cause) {
        printError(cause);
      },
      error.cause);
  } else {
    if constexpr (requires { error.kind; }) {
      std::cerr << " kind=" << static_cast<int>(error.kind);
    }

    if constexpr (requires { error.cause; }) {
      printError(error.cause);
    }

    if constexpr (requires { error.render_error.kind; }) {
      std::cerr << " RenderError=" << static_cast<int>(error.render_error.kind);
    }

    if constexpr (requires { error.raster_error.kind; }) {
      std::cerr << " RasterError=" << static_cast<int>(error.raster_error.kind);
    }

    if constexpr (requires { error.native_code; }) {
      std::cerr << " native=" << error.native_code;
    }
  }
}

template <class T, class E>
T take(std::expected<T, E> result, std::source_location where = std::source_location::current()) {
  if (!result) {
    std::cerr << "unexpected component error at " << where.file_name() << ':' << where.line();
    printError(result.error());
    std::cerr << '\n';
    std::abort();
  }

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
  detail::SurfaceScenePaint sink({local, surface, ancestor, true}, ancestor, frame, error);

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
  detail::SurfaceScenePaint sink({local, surface, surface, true}, surface, frame, error);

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
  explicit ImageProbe(RasterImage image, bool textured = false)
      : image_(std::move(image)), text_(take(GraphemeText::from("caption"))), textured_(textured) {
  }

  ComputedStyle styleDefaults() const override {
    ComputedStyle style;

    if (textured_) {
      style.shadow = ShadowStyle{.mode = ShadowMode::SOLID};
      style.shadowTexture = ShadowTexture::checkerboard();
    }

    return style;
  }

  std::expected<CellSize, TreeError> measure(CellSize available) override {
    return available;
  }

  std::expected<void, TreeError> arrange(CellRect area) override {
    bounds_ = take(CellRect::from({}, area.size()));

    return {};
  }

  std::expected<void, TreeError> paint(PaintContext &context) override {
    check(context.rasterPaint() != nullptr, "widget paint decoration must forward raster capability");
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
  bool textured_{};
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
  for (const bool textured : {false, true}) {
    auto resources = take(RasterContext::create());
    auto image = take(std::move(take(resources.makeBuffer({4, 4}))).seal());
    auto renderer = std::make_shared<CaptureRenderer>();
    example::ReplayTerminal terminal({}, 100);
    auto app = take(Application::create(rasterOptions(resources, renderer), terminal.clock()));
    const auto probe = take(app->tree().emplace<ImageProbe>(app->root(), image, textured));
    StyleEngine styles(app->tree());

    if (textured) {
      take(styles.bind(probe, {.type = "ImageProbe"}));
    }

    ApplicationScene scene;
    auto stats = take(app->run(scene, terminal));

    check(stats.frames == 1 && terminal.closed, "mixed runner did not finish its owning session");
    check(renderer->calls == 1, "mixed runner did not invoke the configured provider");
    check(terminal.output.find("caption") != std::string::npos, "mixed runner lost cell text");
    check(terminal.output.find("\x1bPq?\x1b\\") != std::string::npos, "mixed runner lost raster output");
  }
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

void captureShadowDecorationCoordinates() {
  auto resources = take(RasterContext::create());
  const RasterPaintGeometry geometry{{2, 3}, 1, RasterGeometryProvenance::EXPLICIT_OVERRIDE, resources.domainId()};
  const auto local = take(CellRect::from({}, {4, 2}));
  const auto surface = take(CellRect::from({2, 1}, {4, 2}));
  const auto hiddenBody = take(CellRect::from({}, {}));
  const auto decoration = take(CellRect::from({4, 2}, {3, 2}));
  const auto area = take(CellRect::from({1, 1}, {4, 2}));
  const auto localClip = take(CellRect::from({}, {9, 5}));
  const RgbColor color{20, 40, 60};

  for (const bool textured : {false, true}) {
    auto frame = take(SceneFrame::from({8, 5}, {}, geometry, {1, 1, 1, 1, 1}));
    std::optional<SceneError> error;
    detail::SurfaceScenePaint sink({local, surface, hiddenBody, true}, decoration, frame, error);

    if (textured) {
      const std::array<std::string_view, 1> rows{"# "};
      const auto source = take(ShadowTexture::fromRows(rows));
      const auto paint = std::make_shared<const PreparedTexturedShadow>(
        ShadowStyle{.mode = ShadowMode::SOLID, .color = color}, source, take(source.prepare()));
      const RenderCommand command = TexturedShadowCommand{area, localClip, local, paint};

      take(sink.submit(std::span<const RenderCommand>(&command, 1)));
    } else {
      const RenderCommand command = ShadowCommand{area, localClip, local, color, 50, ShadowMode::SOLID};

      take(sink.submit(std::span<const RenderCommand>(&command, 1)));
    }

    const auto prepared = take(prepareSceneFrame(frame));

    check(!error, "shadow capture unexpectedly failed");
    check(prepared.cells().at({4, 2})->glyph == " " && !prepared.cells().at({4, 2})->style.background,
          "shadow must exclude the translated caster even when its body is fully clipped");
    check(!prepared.cells().at({7, 3})->style.foreground && !prepared.cells().at({7, 3})->style.background,
          "decoration must remain inside its ancestor clip");

    if (textured) {
      check(prepared.cells().at({4, 3})->glyph == " " && prepared.cells().at({5, 3})->glyph == "#",
            "ancestor clipping must not rebase the translated texture phase");
      check(prepared.cells().at({5, 3})->style.foreground == color,
            "textured shadow outside the caster must reach the owning scene");
    } else {
      check(prepared.cells().at({6, 2})->style.background == color,
            "plain shadow must use decoration clip rather than the empty body clip");
    }
  }
}

class StyledShadowProbe final : public SizedWidget {
public:
  explicit StyledShadowProbe(bool textured)
      : SizedWidget({.width = {.minimum = 4, .preferred = 4, .maximum = 4, .mode = SizeMode::FIXED},
                     .height = {.minimum = 2, .preferred = 2, .maximum = 2, .mode = SizeMode::FIXED}}) {
    if (textured) {
      const std::array<std::string_view, 1> rows{"# "};

      texture_ = take(ShadowTexture::fromRows(rows));
    }
  }

  ComputedStyle styleDefaults() const override {
    ComputedStyle style;

    style.shadow = ShadowStyle{.mode = ShadowMode::SOLID, .offset = {2, 1}, .color = {20, 40, 60}};
    style.shadowTexture = texture_;
    return style;
  }

private:
  ShadowTexture texture_;
};

void runStyledShadowsThroughMixedApplication() {
  for (const bool textured : {false, true}) {
    auto resources = take(RasterContext::create());
    auto renderer = std::make_shared<CaptureRenderer>();
    example::ReplayTerminal terminal({}, 100);
    auto app = take(Application::create(rasterOptions(resources, renderer), terminal.clock()));
    const auto column = take(app->tree().emplace<Column>(
      app->root(), LinearOptions{.padding = {.left = 2, .top = 1, .right = 2, .bottom = 1}}));
    const auto caster = take(app->tree().emplace<StyledShadowProbe>(column, textured));
    StyleEngine styles(app->tree());

    take(styles.bind(caster, {.type = "ShadowCaster"}));
    ApplicationScene scene;
    const auto stats = take(app->run(scene, terminal));

    check(stats.frames == 1 && terminal.closed, "styled mixed application must submit its first shadow frame");
    test_support::VtOracle oracle(80, 24);

    oracle.feed(terminal.output);
    const auto cells = oracle.snapshot();
    const auto &outside = cells.cells[2 * 80 + 6]; // Caster begins at (2,1) and ends before column 6.

    if (textured) {
      check(outside.glyph == "#" && outside.style.foreground == RgbColor{20, 40, 60},
            "WidgetTree textured style shadow must survive mixed runtime capture outside its caster");
    } else {
      check(outside.style.background == RgbColor{20, 40, 60},
            "WidgetTree plain style shadow must survive mixed runtime capture outside its caster");
    }
  }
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
  captureShadowDecorationCoordinates();
  runStyledShadowsThroughMixedApplication();
  runMixedApplication();
  runReadyMixedApplication();
  rejectUnqualifiedStartup();
  stopDuringPreparation();
}
