// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>
#include <portals/scene_frame.hpp>

#include <algorithm>
#include <array>
#include <limits>
#include <stop_token>
#include <string>
#include <type_traits>
#include <utility>

using namespace portals;

namespace {
template <class T, class E> T take(std::expected<T, E> result) {
  REQUIRE(result.has_value());

  return std::move(*result);
}

CellRect box(int x, int y, int width, int height) {
  return take(CellRect::from({x, y}, {width, height}));
}

SceneLimits smallLimits() {
  SceneLimits limits;

  limits.render.buffer.max_columns = 64;
  limits.render.buffer.max_rows = 32;
  limits.render.buffer.max_cells = 2048;
  limits.render.buffer.max_glyphs = 256;
  limits.render.buffer.max_glyph_bytes = 32768;
  limits.render.buffer.max_styles = 32;

  return limits;
}

struct Fixture {
  RasterContext context = take(RasterContext::create());
  RasterImage image = take(std::move(take(context.makeBuffer({12, 12}))).seal());
  RasterPaintGeometry geometry{{2, 3}, 7, RasterGeometryProvenance::EXPLICIT_OVERRIDE, context.domainId()};
  SceneStamp stamp{1, 2, 3, 4, 5};

  SceneFrame scene(CellSize size = {6, 4}, SceneLimits limits = smallLimits()) {
    return take(SceneFrame::from(size, {}, geometry, stamp, limits));
  }

  RasterCommand raster(CanvasPixelRect placement = {0, 0, 12, 12}, int z = 0) {
    return {image, {0, 0, 12, 12}, placement, placement, box(0, 0, 6, 4), geometry, z};
  }
};

void text(SceneFrame &frame, std::string_view bytes, CellPoint origin = {0, 0}, int z = 0, CellStyle style = {}) {
  const auto source = take(GraphemeText::from(bytes));
  const std::array<RenderCommand, 1> commands{TextCommand{origin, source, box(0, 0, 64, 32), style, z}};

  REQUIRE(frame.submit(commands));
}

void fill(SceneFrame &frame, CellRect area, int z = 0) {
  const std::array<RenderCommand, 1> commands{FillCommand{area, area, {}, z}};

  REQUIRE(frame.submit(commands));
}

bool covered(const PreparedScene &scene, int x, int y) {
  for (const auto &raster : scene.rasters()) {
    const auto clip = raster.clip;

    if (x >= clip.x && x < clip.x + clip.width && y >= clip.y && y < clip.y + clip.height) {
      return true;
    }
  }

  return false;
}

std::int64_t visibleArea(const PreparedScene &scene) {
  std::int64_t area{};

  for (const auto &raster : scene.rasters()) {
    area += static_cast<std::int64_t>(raster.clip.width) * raster.clip.height;
  }

  return area;
}

struct InitializationProbe {
  static inline std::size_t constructed{};
  static inline std::size_t destroyed{};
  char value{};

  InitializationProbe() {
    ++constructed;
  }

  ~InitializationProbe() {
    ++destroyed;
  }
};
} // namespace

static_assert(!std::is_copy_constructible_v<SceneFrame>);
static_assert(std::is_nothrow_move_constructible_v<SceneFrame>);
static_assert(!std::is_copy_constructible_v<PreparedScene>);
static_assert(std::is_nothrow_move_constructible_v<PreparedScene>);

TEST_CASE("Scene snapshot owns selected text before the source dies") {
  Fixture fixture;
  auto frame = fixture.scene();

  {
    auto source = take(GraphemeText::from("ignoredHelloignored"));
    const std::array<RenderCommand, 1> commands{TextCommand{{0, 0}, source, box(0, 0, 6, 4), {}, 0, 7, 5}};

    REQUIRE(frame.submit(commands));
    source = take(GraphemeText::from("changed"));
  }

  auto prepared = take(prepareSceneFrame(frame));

  CHECK(prepared.cells().at({0, 0})->glyph == "H");
  CHECK(prepared.cells().at({4, 0})->glyph == "o");
  CHECK(prepared.cells().at({5, 0})->glyph == " ");
}

TEST_CASE("Scene snapshot owns images independently of the resource context") {
  auto prepared = [] {
    Fixture fixture;
    auto frame = fixture.scene();

    REQUIRE(frame.submit(fixture.raster()));

    return take(prepareSceneFrame(frame));
  }();

  REQUIRE(prepared.rasters().size() == 1);
  CHECK(prepared.rasters()[0].image.valid());
  CHECK(prepared.rasters()[0].image.pixels().size() == 12 * 12 * 3);
}

TEST_CASE("Text above raster excludes complete text cells from image pixels") {
  Fixture fixture;
  auto frame = fixture.scene();

  REQUIRE(frame.submit(fixture.raster()));
  text(frame, "A", {2, 1});

  auto prepared = take(prepareSceneFrame(frame));

  CHECK(prepared.cells().at({2, 1})->glyph == "A");
  CHECK(visibleArea(prepared) == 12 * 12 - 2 * 3);

  for (int y = 0; y < 12; ++y) {
    for (int x = 0; x < 12; ++x) {
      CHECK(covered(prepared, x, y) == !(x >= 4 && x < 6 && y >= 3 && y < 6));
    }
  }
}

TEST_CASE("Raster above text clears the entire touched wide glyph and its text attributes") {
  Fixture fixture;
  auto frame = fixture.scene();
  CellStyle style;

  style.foreground = RgbColor{255, 0, 0};
  style.background = RgbColor{2, 3, 4};
  style.underline = true;
  text(frame, "界", {1, 1}, 0, style);

  auto raster = fixture.raster({4, 3, 1, 1});

  REQUIRE(frame.submit(raster));

  auto prepared = take(prepareSceneFrame(frame));

  CHECK(prepared.cells().at({1, 1})->glyph == " ");
  CHECK(prepared.cells().at({2, 1})->glyph == " ");
  CHECK(prepared.cells().at({1, 1})->cell.kind != CellKind::CONTINUATION);
  CHECK(prepared.cells().at({2, 1})->cell.kind != CellKind::CONTINUATION);
  CHECK(prepared.cells().at({1, 1})->style.background == style.background);
  CHECK_FALSE(prepared.cells().at({1, 1})->style.underline);
  CHECK_FALSE(prepared.cells().at({2, 1})->style.foreground.has_value());
  CHECK(visibleArea(prepared) == 1);
}

TEST_CASE("Ascending z order overrides emission order and equal z preserves emission") {
  Fixture fixture;
  auto image_above = fixture.scene();

  REQUIRE(image_above.submit(fixture.raster({0, 0, 12, 12}, 1)));
  text(image_above, "A", {0, 0}, 0);

  auto first = take(prepareSceneFrame(image_above));

  CHECK(first.cells().at({0, 0})->glyph == " ");
  CHECK(covered(first, 0, 0));

  auto text_above = fixture.scene();

  text(text_above, "A", {0, 0}, 1);
  REQUIRE(text_above.submit(fixture.raster({0, 0, 12, 12}, 0)));

  auto second = take(prepareSceneFrame(text_above));

  CHECK(second.cells().at({0, 0})->glyph == "A");
  CHECK_FALSE(covered(second, 0, 0));
}

TEST_CASE("Modal fill hides images and a later independent scene restores them") {
  Fixture fixture;
  auto modal = fixture.scene();

  REQUIRE(modal.submit(fixture.raster()));
  fill(modal, box(1, 1, 4, 2), 2);

  auto prepared_modal = take(prepareSceneFrame(modal));

  CHECK(visibleArea(prepared_modal) == 144 - 8 * 6);
  CHECK_FALSE(covered(prepared_modal, 2, 3));

  auto restored = fixture.scene();

  REQUIRE(restored.submit(fixture.raster()));

  auto prepared_restored = take(prepareSceneFrame(restored));

  CHECK(visibleArea(prepared_restored) == 144);
  CHECK(covered(prepared_restored, 2, 3));
}

TEST_CASE("Overlapping images resolve into disjoint visible fragments") {
  Fixture fixture;
  auto frame = fixture.scene();
  auto second_image = take(std::move(take(fixture.context.makeBuffer({12, 12}))).seal());

  REQUIRE(frame.submit(fixture.raster()));

  auto upper = fixture.raster({2, 3, 8, 6});

  upper.image = second_image;
  REQUIRE(frame.submit(upper));

  auto prepared = take(prepareSceneFrame(frame));

  CHECK(visibleArea(prepared) == 144);

  for (int y = 0; y < 12; ++y) {
    for (int x = 0; x < 12; ++x) {
      int count{};

      for (const auto &raster : prepared.rasters()) {
        if (x >= raster.clip.x && x < raster.clip.x + raster.clip.width && y >= raster.clip.y &&
            y < raster.clip.y + raster.clip.height) {
          ++count;
          CHECK(raster.image.id() == (x >= 2 && x < 10 && y >= 3 && y < 9 ? second_image.id() : fixture.image.id()));
        }
      }

      CHECK(count == 1);
    }
  }
}

TEST_CASE("Raster clipping keeps the full source and destination scaling map") {
  Fixture fixture;
  auto frame = fixture.scene();
  auto raster = fixture.raster({-5, -3, 20, 18});

  raster.clip = {-2, 2, 14, 9};
  raster.cell_clip = box(1, 1, 3, 2);
  REQUIRE(frame.submit(raster));

  auto prepared = take(prepareSceneFrame(frame));

  REQUIRE(prepared.rasters().size() == 1);
  CHECK(prepared.rasters()[0].source == raster.source);
  CHECK(prepared.rasters()[0].destination == raster.destination);
  CHECK(prepared.rasters()[0].clip == CanvasPixelRect{2, 3, 6, 6});
}

TEST_CASE("Offscreen commands are validated and retain no visible tiles") {
  Fixture fixture;
  auto frame = fixture.scene();

  REQUIRE(frame.submit(fixture.raster({100, 100, 12, 12})));

  auto prepared = take(prepareSceneFrame(frame));

  CHECK(prepared.rasters().empty());

  auto invalid = fixture.raster({100, 100, 12, 12});

  invalid.source.width = 13;
  CHECK(frame.submit(invalid).error().kind == SceneErrorKind::RASTER_ERROR);
  invalid = fixture.raster();
  ++invalid.geometry.revision;
  CHECK(frame.submit(invalid).error().kind == SceneErrorKind::GEOMETRY_MISMATCH);
}

TEST_CASE("Clipped wide text does not partially paint or occlude pixels") {
  Fixture fixture;
  auto frame = fixture.scene();

  REQUIRE(frame.submit(fixture.raster()));

  const auto source = take(GraphemeText::from("界"));
  const std::array<RenderCommand, 1> commands{TextCommand{{5, 0}, source, box(0, 0, 6, 4)}};

  REQUIRE(frame.submit(commands));

  auto prepared = take(prepareSceneFrame(frame));

  CHECK(prepared.cells().at({5, 0})->glyph == " ");
  CHECK(visibleArea(prepared) == 144);
}

TEST_CASE("Batch snapshot rejection preserves the preceding collector and its budgets") {
  Fixture fixture;
  auto limits = smallLimits();

  limits.render.max_text_bytes = 3;

  auto frame = fixture.scene({6, 4}, limits);

  text(frame, "A");

  const auto first = take(GraphemeText::from("B"));
  const auto last = take(GraphemeText::from("long"));
  const std::array<RenderCommand, 2> commands{TextCommand{{1, 0}, first, box(0, 0, 6, 4)},
                                              TextCommand{{2, 0}, last, box(0, 0, 6, 4)}};

  CHECK(frame.submit(commands).error().kind == SceneErrorKind::TEXT_BYTE_LIMIT);
  text(frame, "C", {1, 0});

  auto prepared = take(prepareSceneFrame(frame));

  CHECK(prepared.cells().at({0, 0})->glyph == "A");
  CHECK(prepared.cells().at({1, 0})->glyph == "C");
  CHECK(prepared.cells().at({2, 0})->glyph == " ");
}

TEST_CASE("Command metadata tile and work limits reject without truncation") {
  Fixture fixture;
  auto limits = smallLimits();

  limits.render.max_commands = 1;

  auto command_limited = fixture.scene({6, 4}, limits);

  text(command_limited, "A");
  CHECK(command_limited.submit(fixture.raster()).error().kind == SceneErrorKind::COMMAND_LIMIT);

  limits = smallLimits();
  limits.max_visible_tiles = 3;

  auto tile_limited = fixture.scene({6, 4}, limits);

  REQUIRE(tile_limited.submit(fixture.raster()));
  text(tile_limited, "A", {2, 1});
  CHECK(prepareSceneFrame(tile_limited).error().kind == SceneErrorKind::TILE_LIMIT);

  limits = smallLimits();
  // Admit one fixed operation, but leave too little work for its cell cleanup.
  limits.max_geometry_work = sizeof(RasterCommand) + 64;

  auto work_limited = fixture.scene({6, 4}, limits);

  REQUIRE(work_limited.submit(fixture.raster()));
  CHECK(prepareSceneFrame(work_limited).error().kind == SceneErrorKind::WORK_LIMIT);

  limits = smallLimits();
  limits.max_metadata_bytes = 1;
  CHECK(SceneFrame::from({6, 4}, {}, fixture.geometry, fixture.stamp, limits).error().kind ==
        SceneErrorKind::METADATA_LIMIT);
}

TEST_CASE("Preparation cancellation returns no partial cells or image ownership") {
  Fixture fixture;
  auto frame = fixture.scene();

  REQUIRE(frame.submit(fixture.raster()));

  std::stop_source stop;

  stop.request_stop();
  CHECK(prepareSceneFrame(frame, stop.get_token()).error().kind == SceneErrorKind::CANCELLED);
  CHECK(prepareSceneFrame(frame).has_value());
}

TEST_CASE("An empty paint list still budgets cell and intern-pool initialization") {
  Fixture fixture;
  auto limits = smallLimits();

  limits.max_geometry_work = 0;

  auto no_work = fixture.scene({6, 4}, limits);

  CHECK(prepareSceneFrame(no_work).error().kind == SceneErrorKind::WORK_LIMIT);

  limits.max_geometry_work = 1024;

  auto insufficient_initialization = fixture.scene({6, 4}, limits);

  CHECK(prepareSceneFrame(insufficient_initialization).error().kind == SceneErrorKind::WORK_LIMIT);

  auto sufficient = fixture.scene();

  CHECK(prepareSceneFrame(sufficient).has_value());
}

TEST_CASE("Cancelled array initialization stops between chunks and destroys only the constructed prefix") {
  struct Cancelled {};

  struct Budget {
    std::size_t calls{};
    std::size_t max_chunk{};
    std::stop_source stop;

    static void spend(void *opaque, std::size_t count) {
      auto &self = *static_cast<Budget *>(opaque);

      self.max_chunk = std::max(self.max_chunk, count);

      if (++self.calls == 3) {
        self.stop.request_stop();
      }

      if (self.stop.stop_requested()) {
        throw Cancelled{};
      }
    }
  } budget;

  InitializationProbe::constructed = 0;
  InitializationProbe::destroyed = 0;

  CHECK_THROWS_AS(detail::makeBudgetedArray<InitializationProbe>(10000, Budget::spend, &budget), Cancelled);
  CHECK(InitializationProbe::constructed == 4096);
  CHECK(InitializationProbe::destroyed == InitializationProbe::constructed);
  CHECK(budget.max_chunk <= 4096);
}

TEST_CASE("Structural metadata and publication survive ownership transfer independently") {
  Fixture fixture;
  auto frame = fixture.scene();

  frame.setPublication(8);
  REQUIRE(frame.submit(fixture.raster()));

  auto prepared = take(prepareSceneFrame(frame));

  frame.setPublication(9);
  CHECK(prepared.stamp() == frame.stamp());
  CHECK(prepared.publication() == 8);
  CHECK(frame.publication() == 9);

  auto transferred = std::move(frame);

  CHECK_FALSE(frame.valid());
  CHECK(prepareSceneFrame(frame).error().kind == SceneErrorKind::INVALID_ARGUMENT);
  CHECK(frame.submit(fixture.raster()).error().kind == SceneErrorKind::INVALID_ARGUMENT);
  CHECK(transferred.valid());

  auto moved_prepared = std::move(prepared);

  CHECK_FALSE(prepared.valid());
  CHECK(prepared.rasters().empty());
  CHECK(moved_prepared.stamp() == fixture.stamp);
}

TEST_CASE("Huge validated graphemes are copied and interned without reparsing") {
  Fixture fixture;
  auto frame = fixture.scene();
  std::string bytes = "e";

  for (int index = 0; index < 6000; ++index) {
    bytes += "\xCC\x81";
  }

  const auto source = take(GraphemeText::from(bytes));
  const std::array<RenderCommand, 1> commands{TextCommand{{0, 0}, source, box(0, 0, 6, 4)}};

  REQUIRE(source.graphemes().size() == 1);
  REQUIRE(frame.submit(commands));

  auto prepared = take(prepareSceneFrame(frame));

  CHECK(prepared.cells().at({0, 0})->glyph == bytes);
}

TEST_CASE("Invalid graphics geometry and checked viewport products reject at creation") {
  Fixture fixture;
  auto geometry = fixture.geometry;

  geometry.units_per_cell.width = 0;
  CHECK(SceneFrame::from({6, 4}, {}, geometry, fixture.stamp).error().kind == SceneErrorKind::INVALID_ARGUMENT);
  geometry = fixture.geometry;
  geometry.units_per_cell.width = std::numeric_limits<std::int32_t>::max();
  CHECK(SceneFrame::from({2, 4}, {}, geometry, fixture.stamp).error().kind == SceneErrorKind::INVALID_ARGUMENT);
}
