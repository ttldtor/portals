// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/canvas.hpp>
#include <portals/raster_paint.hpp>

#include <array>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <type_traits>

namespace {
using namespace portals;
int failures{};

void check(bool value, const char *message) {
  if (!value) {
    std::cerr << message << '\n';
    ++failures;
  }
}

template <class T, class E> T take(std::expected<T, E> value) {
  if (!value) {
    std::abort();
  }

  if constexpr (!std::is_void_v<T>) {
    return std::move(*value);
  }
}

struct CellSink : PaintContext {
  std::size_t cells{};

  std::expected<void, TreeError> submit(std::span<const RenderCommand> commands) override {
    cells += commands.size();

    return {};
  }
};

struct ImageSink : CellSink, RasterPaintContext {
  RasterPaintGeometry metrics{{8, 16}, 1, RasterGeometryProvenance::EXPLICIT_OVERRIDE};
  std::optional<RasterCommand> retained;
  int mode{};
  RasterImage *caller_image{};

  RasterPaintContext *rasterPaint() noexcept override {
    return this;
  }

  RasterPaintGeometry geometry() const noexcept override {
    return metrics;
  }

  std::expected<void, RasterError> submit(RasterCommand command) override {
    if (mode == 1) {
      return std::unexpected(RasterError{RasterErrorKind::RESOURCE_LIMIT, RasterErrorPhase::ADMIT, command.image.id()});
    }

    if (mode == 2) {
      throw std::bad_alloc();
    }

    if (mode == 3) {
      throw std::runtime_error("paint sink");
    }

    if (mode == 4) {
      *caller_image = {};

      throw std::runtime_error("caller image reset");
    }

    retained = std::move(command);

    return {};
  }
};

void compatibilityAndOwnership() {
  static_assert(
    std::is_same_v<RenderCommand, std::variant<TextCommand, FillCommand, ShadowCommand, TexturedShadowCommand>>);
  static_assert(requires(Canvas &canvas, const RasterImage &image) { canvas.image(image, CanvasPixelRect{}, {}); });
  static_assert(!std::is_convertible_v<CellRect, CanvasPixelRect>);
  static_assert(!std::is_convertible_v<ImagePixelRect, CanvasPixelRect>);

  auto context = take(RasterContext::create());
  auto image = take(std::move(take(context.makeBuffer({2, 2}))).seal());
  auto clip = take(CellRect::from({1, 1}, {2, 2}));
  CellSink oldSink;
  Canvas oldCanvas(oldSink, clip);
  auto unsupported = oldCanvas.image(image, {0, 0, 32, 64}, {0, 0, 2, 2});
  check(!unsupported && unsupported.error().kind == RasterErrorKind::UNSUPPORTED, "old sink explicitly unsupported");
  take(oldCanvas.point({1, 1}));
  check(oldSink.cells == 1, "old point operation unchanged");

  ImageSink sink;
  sink.metrics.resource_domain = context.domainId();
  {
    Canvas canvas(sink, clip);
    take(canvas.image(image, {0, 0, 32, 64}, {0, 0, 2, 2}, 0, RgbColor{40, 44, 52}));
  }

  const auto identity = image.id();
  image = {};
  context.close();
  check(sink.retained && sink.retained->image.id() == identity, "sink owns image beyond caller/frame/context");
  check(sink.retained && sink.retained->image.pixels().size() == 12, "retained pixels remain valid");
  check(sink.retained && sink.retained->clip == CanvasPixelRect{8, 16, 16, 32}, "explicit cell-to-pixel clip");
  check(sink.retained && sink.retained->destination == CanvasPixelRect{0, 0, 32, 64},
        "clipping keeps original mapping");
  check(sink.retained && sink.retained->geometry.revision == 1, "geometry stamp owned");
  check(sink.retained && sink.retained->transparent_color == std::optional<RgbColor>{RgbColor{40, 44, 52}},
        "Canvas retains the exact color key by value");
}

void validationAndClipping() {
  auto context = take(RasterContext::create());
  auto image = take(std::move(take(context.makeBuffer({4, 4}))).seal());
  ImageSink sink;
  sink.metrics.resource_domain = context.domainId();
  Canvas canvas(sink, take(CellRect::from({0, 0}, {2, 2})));
  auto badSource = canvas.image(image, {0, 0, 16, 32}, {3, 0, 2, 4});
  check(!badSource && badSource.error().kind == RasterErrorKind::INVALID_GEOMETRY, "source outside image rejected");
  check(!sink.retained, "invalid source not submitted");
  auto overflow = canvas.image(image, {std::numeric_limits<std::int32_t>::max(), 0, 1, 2}, {0, 0, 4, 4});
  check(!overflow && overflow.error().kind == RasterErrorKind::INVALID_GEOMETRY, "destination overflow rejected");
  take(canvas.image(image, {16, 0, 8, 16}, {0, 0, 4, 4}));
  check(!sink.retained, "touching exclusive clip edge is invisible");
  take(canvas.image(image, {-8, -16, 16, 32}, {1, 1, 2, 2}));
  check(sink.retained && sink.retained->clip == CanvasPixelRect{0, 0, 8, 16}, "negative destination clipped");
  check(sink.retained && sink.retained->source == ImagePixelRect{1, 1, 2, 2}, "source crop remains exact");
  sink.retained.reset();
  sink.metrics.units_per_cell.width = 0;
  auto unknown = canvas.image(image, {0, 0, 8, 16}, {0, 0, 4, 4});
  check(!unknown && unknown.error().kind == RasterErrorKind::GEOMETRY_UNAVAILABLE, "unknown metrics rejected");
  check(!sink.retained, "invalid metrics not submitted");

  auto foreign = take(RasterContext::create());
  auto other = take(std::move(take(foreign.makeBuffer({1, 1}))).seal());
  sink.metrics.units_per_cell = {8, 16};

  auto foreignResult = canvas.image(other, {0, 0, 8, 16});
  check(!foreignResult && foreignResult.error().kind == RasterErrorKind::INVALID_ARGUMENT, "foreign domain rejected");

  auto noImage = canvas.image(RasterImage{}, {0, 0, 8, 16});
  check(!noImage && noImage.error().kind == RasterErrorKind::INVALID_ARGUMENT, "empty handle rejected");

  const auto max = std::numeric_limits<std::int32_t>::max();
  sink.metrics.units_per_cell = {max, max};
  sink.retained.reset();
  Canvas huge(sink, take(CellRect::from({}, {max, max})));
  take(huge.image(image, {max - 1, max - 1, 1, 1}));
  check(sink.retained && sink.retained->clip == CanvasPixelRect{max - 1, max - 1, 1, 1},
        "extreme cell-unit multiplication intersects before narrowing");
  sink.retained.reset();
  Canvas remote(sink, take(CellRect::from({max - 1, max - 1}, {1, 1})));
  take(remote.image(image, {0, 0, 1, 1}));
  check(!sink.retained, "faraway cell clip cannot wrap into destination");

  CellSink oldSink;
  Canvas empty(oldSink, {});
  take(empty.image(image, {0, 0, 8, 16}, {0, 0, 4, 4}));
  check(oldSink.cells == 0, "empty clip needs no raster capability");
}

void explicitPaintOrder() {
  auto context = take(RasterContext::create());
  auto image = take(std::move(take(context.makeBuffer({1, 1}))).seal());
  ImageSink sink;
  sink.metrics.resource_domain = context.domainId();
  Canvas canvas(sink, take(CellRect::from({}, {1, 1})));

  take(canvas.image(image, {0, 0, 8, 16}, {0, 0, 1, 1}, 7));
  check(sink.retained && sink.retained->z == 7, "explicit paint order survives owning capture");
}

void sinkFailures() {
  auto context = take(RasterContext::create());
  auto image = take(std::move(take(context.makeBuffer({1, 1}))).seal());
  ImageSink sink;
  sink.metrics.resource_domain = context.domainId();
  Canvas canvas(sink, take(CellRect::from({}, {1, 1})));
  const std::array kinds{RasterErrorKind::RESOURCE_LIMIT, RasterErrorKind::ALLOCATION_FAILURE,
                         RasterErrorKind::PREPARATION_FAILED};

  for (int mode = 1; mode <= 3; ++mode) {
    sink.mode = mode;

    auto result = canvas.image(image, {0, 0, 8, 16}, {0, 0, 1, 1});
    check(!result && result.error().kind == kinds[static_cast<std::size_t>(mode - 1)], "sink errors remain checked");
    check(!result && result.error().id == image.id(), "error identity owns its value");
    check(!sink.retained && image.pixels().size() == 3, "failure preserves caller resource");
  }

  const auto originalId = image.id();
  sink.mode = 4;
  sink.caller_image = &image;

  auto reentered = canvas.image(image, {0, 0, 8, 16});
  check(!reentered && reentered.error().id == originalId, "extension mutation cannot erase owning error identity");
  check(!image.valid(), "fixture really reset caller image during sink callback");
}
} // namespace

int main() {
  compatibilityAndOwnership();
  validationAndClipping();
  sinkFailures();
  explicitPaintOrder();

  return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
