// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_USE_STD_HEADERS
#include "../src/widgets/progress_effect_render.hpp"
#include <array>
#include <cstdlib>
#include <doctest.h>
#include <limits>
#include <new>
#include <portals/layout.hpp>
#include <portals/progress_effect.hpp>
#include <portals/ui_mount.hpp>
#include <portals/ui_progress_effect.hpp>
#include <stdexcept>
#include <type_traits>
#include <vector>

namespace allocation_test {
thread_local std::ptrdiff_t remaining = -1;
thread_local std::size_t allocations{};
thread_local void (*hook)(void *){};
thread_local void *hookContext{};
} // namespace allocation_test

void *operator new(std::size_t size) {
  ++allocation_test::allocations;
  if (const auto hook = std::exchange(allocation_test::hook, nullptr))
    hook(allocation_test::hookContext);
  if (allocation_test::remaining == 0)
    throw std::bad_alloc();
  if (allocation_test::remaining > 0)
    --allocation_test::remaining;
  if (auto *pointer = std::malloc(size ? size : 1))
    return pointer;
  throw std::bad_alloc();
}

void *operator new[](std::size_t size) {
  return ::operator new(size);
}

void operator delete(void *pointer) noexcept {
  std::free(pointer);
}

void operator delete[](void *pointer) noexcept {
  std::free(pointer);
}

void operator delete(void *pointer, std::size_t) noexcept {
  std::free(pointer);
}

void operator delete[](void *pointer, std::size_t) noexcept {
  std::free(pointer);
}

namespace {
using namespace portals;

template <class T, class E> T take(std::expected<T, E> result) {
  if (!result)
    throw std::runtime_error("Unexpected checked API failure");
  if constexpr (!std::is_void_v<T>)
    return std::move(*result);
}

struct Fixture {
  std::unique_ptr<Scheduler> scheduler = take(Scheduler::create());
  std::unique_ptr<WidgetTree> tree = take(WidgetTree::create(*scheduler));
  Node<Widget> root = take(tree->root());
};

struct Sink : PaintContext {
  std::vector<RenderCommand> commands = std::vector<RenderCommand>(std::initializer_list<RenderCommand>{});

  std::expected<void, TreeError> submit(std::span<const RenderCommand> values) override {
    for (const auto &value : values)
      commands.push_back(value);
    return {};
  }
};

std::string pixels(Fixture &fixture, Node<ProgressEffect> node, CellSize size, WidthPolicy policy = {}) {
  std::string result(0, '\0');
  take(fixture.tree->frame([&] {
    const auto bounds = take(CellRect::from({}, size));
    take(fixture.tree->arrange(fixture.root, bounds, bounds));
    take(fixture.tree->arrange(node, bounds, bounds));
    Sink sink;
    take(fixture.tree->paint(node, sink));
    const auto buffer = take(renderFullFrame(size, sink.commands, policy));
    for (int y = 0; y < size.height; ++y)
      for (int x = 0; x < size.width; ++x)
        result += take(buffer.at({x, y})).glyph;
  }));
  return result;
}
} // namespace

TEST_CASE("progress effect stable names and finite geometry") {
  using namespace portals;
  CHECK(PROGRESS_EFFECT_NAMES.size() == 50);
  for (std::size_t i = 0; i < PROGRESS_EFFECT_NAMES.size(); ++i)
    CHECK(progressEffectPreset(PROGRESS_EFFECT_NAMES[i]) == static_cast<ProgressEffectPreset>(i));
  CHECK_FALSE(progressEffectPreset("unknown"));
  Fixture f;
  auto node = take(f.tree->emplace<ProgressEffect>(
    f.root, ProgressEffectOptions{.glyphs = PrimitiveGlyphs::ASCII, .maxPreparedCells = 32}));
  ProgressEffectState state;
  state.progress.value = .5;
  CHECK(prepareProgressEffect(*f.tree, node, ProgressEffectPreset::LOADING_SMOOTH, state, {8, 1}));
  CHECK(pixels(f, node, {8, 1}) == "####....");
  const auto invalid = prepareProgressEffect(*f.tree, node, ProgressEffectPreset::LOADING_SMOOTH, state, {33, 1});
  REQUIRE_FALSE(invalid);
  CHECK(invalid.error() == TreeError::WOULD_BLOCK);
  CHECK(pixels(f, node, {8, 1}) == "####....");
  state.progress.value = std::numeric_limits<double>::quiet_NaN();
  CHECK_FALSE(prepareProgressEffect(*f.tree, node, ProgressEffectPreset::LOADING_SMOOTH, state, {8, 1}));
  CHECK(pixels(f, node, {8, 1}) == "####....");
  state.progress.value = .5;
  CHECK(prepareProgressEffect(*f.tree, node, ProgressEffectPreset::LOADING_SMOOTH, state, {INT32_MAX, 0}));
  CHECK(prepareProgressEffect(*f.tree, node, ProgressEffectPreset::LOADING_SMOOTH, state, {0, INT32_MAX}));
}

TEST_CASE("progress effect publishes atomically under allocation failure") {
  Fixture f;
  auto node = take(f.tree->emplace<ProgressEffect>(f.root, ProgressEffectOptions{.glyphs = PrimitiveGlyphs::ASCII}));
  ProgressEffectState state;
  state.progress.value = .5;
  take(prepareProgressEffect(*f.tree, node, ProgressEffectPreset::LOADING_SMOOTH, state, {8, 1}));
  const auto original = pixels(f, node, {8, 1});
  state.progress.value = .75;
  bool succeeded = false;
  for (std::ptrdiff_t budget = 0; budget < 64; ++budget) {
    allocation_test::remaining = budget;
    const auto result = prepareProgressEffect(*f.tree, node, ProgressEffectPreset::LOADING_SMOOTH, state, {8, 1});
    allocation_test::remaining = -1;
    if (result) {
      succeeded = true;
      break;
    }
    CHECK(result.error() == TreeError::NO_MEMORY);
    CHECK(pixels(f, node, {8, 1}) == original);
  }
  CHECK(succeeded);
  CHECK(pixels(f, node, {8, 1}) == "######..");
  auto counted = take(f.tree->emplace<ProgressEffect>(f.root));
  const auto before = allocation_test::allocations;
  take(prepareProgressEffect(*f.tree, counted, ProgressEffectPreset::LOADING_SMOOTH, state, {8, 1}));
  const auto coldAllocations = allocation_test::allocations - before;
  REQUIRE(coldAllocations > 0);
  INFO("Complete successful cold-atlas allocation count: " << coldAllocations);
  auto fresh = take(f.tree->emplace<ProgressEffect>(f.root));
  bool coldSucceeded = false;
  // The measured successful path gives a finite exact sweep bound, without increasing production caps.
  for (std::size_t budget = 0; budget <= coldAllocations; ++budget) {
    allocation_test::remaining = static_cast<std::ptrdiff_t>(budget);
    const auto result = prepareProgressEffect(*f.tree, fresh, ProgressEffectPreset::LOADING_SMOOTH, state, {8, 1});
    allocation_test::remaining = -1;
    if (result) {
      coldSucceeded = true;
      break;
    }
    CHECK(result.error() == TreeError::NO_MEMORY);
    std::optional<CellSize> prepared;
    take(f.tree->edit(fresh, [&](const ProgressEffect &effect) {
      prepared = effect.preparedSize();
    }));
    CHECK_FALSE(prepared);
  }
  CHECK(coldSucceeded);
}

TEST_CASE("progress effect paint borrows owned glyphs without allocating") {
  Fixture f;
  const auto node = take(f.tree->emplace<ProgressEffect>(f.root));
  ProgressEffectState state;
  state.progress.value = .5;
  take(prepareProgressEffect(*f.tree, node, ProgressEffectPreset::LOADING_SMOOTH, state, {8, 1}));
  take(f.tree->frame([&] {
    const auto bounds = take(CellRect::from({}, {8, 1}));
    take(f.tree->arrange(f.root, bounds, bounds));
    take(f.tree->arrange(node, bounds, bounds));
    Sink sink;
    sink.commands.reserve(9);
    allocation_test::remaining = 0;
    const auto painted = f.tree->paint(node, sink);
    allocation_test::remaining = -1;
    CHECK(painted);
    CHECK(sink.commands.size() == 9);
  }));
}

TEST_CASE("progress effect recipe remains cold and observes a checked node") {
  auto app = take(Application::create());
  auto scene = take(ManagedScene::create(*app));
  portals::ui::Ref<ProgressEffect> reference;
  const auto node = take(portals::ui::mount(*scene, portals::ui::progressEffect(reference)));
  CHECK(reference.node() == node);
}

TEST_CASE("progress effect rejects frame mutation and same-surface reentry, and survives removal") {
  Fixture f;
  const auto surface = take(f.tree->emplace<ProgressEffect>(f.root));
  ProgressEffectState state;
  state.progress.value = .5;
  take(prepareProgressEffect(*f.tree, surface, ProgressEffectPreset::LOADING_SMOOTH, state, {8, 1}));
  take(f.tree->frame([&] {
    const auto blocked = prepareProgressEffect(*f.tree, surface, ProgressEffectPreset::LOADING_SMOOTH, state, {8, 1});
    CHECK(blocked == std::unexpected(TreeError::WOULD_BLOCK));
  }));

  struct Context {
    WidgetTree *tree;
    Node<ProgressEffect> node;
    std::expected<void, TreeError> result;
  };

  Context context{f.tree.get(), surface, {}};
  allocation_test::hookContext = &context;
  allocation_test::hook = [](void *pointer) {
    auto &c = *static_cast<Context *>(pointer);
    c.result = prepareProgressEffect(*c.tree, c.node, ProgressEffectPreset::LOADING_SMOOTH, {}, {8, 1});
  };
  take(prepareProgressEffect(*f.tree, surface, ProgressEffectPreset::LOADING_SMOOTH, state, {8, 1}));
  CHECK(context.result == std::unexpected(TreeError::WOULD_BLOCK));
  allocation_test::hook = [](void *pointer) {
    auto &c = *static_cast<Context *>(pointer);
    c.result = c.tree->remove(c.node);
  };
  const auto removed = prepareProgressEffect(*f.tree, surface, ProgressEffectPreset::LOADING_SMOOTH, state, {8, 1});
  allocation_test::hook = nullptr;
  allocation_test::hookContext = nullptr;
  CHECK(context.result);
  CHECK(removed == std::unexpected(TreeError::STALE_NODE));
}

TEST_CASE("progress effect palette follows both themes without preparing again") {
  auto app = take(Application::create());
  auto scene = take(ManagedScene::create(*app));
  const auto surface =
    take(portals::ui::mount(*scene, portals::ui::progressEffect(ProgressEffectOptions{.preferredWidth = 8})));
  ProgressEffectState state;
  state.progress.value = .5;
  take(prepareProgressEffect(app->tree(), surface, ProgressEffectPreset::LOADING_SMOOTH, state, {8, 1}));
  for (const bool light : {false, true}) {
    take(scene->theme(light ? catppuccinLatteTheme() : nordTheme()));
    take(scene->prepare(*app, {8, 1}));
    take(app->tree().frame([&] {
      const auto bounds = take(CellRect::from({}, {8, 1}));
      take(layoutTree(app->tree(), take(app->tree().root()), bounds, bounds));
      Sink sink;
      take(app->tree().paint(surface, sink));
      const auto frame = take(renderFullFrame({8, 1}, sink.commands));
      const auto expectedBackground = light ? RgbColor{0xEF, 0xF1, 0xF5} : RgbColor{0x2E, 0x34, 0x40};
      const auto expectedForeground = light ? RgbColor{0x4C, 0x4F, 0x69} : RgbColor{0xD8, 0xDE, 0xE9};
      for (int x = 0; x < 8; ++x)
        CHECK(take(frame.at({x, 0})).style.background == expectedBackground);
      CHECK(take(frame.at({0, 0})).style.foreground == expectedForeground);
    }));
  }
}

TEST_CASE("progress effect shared state keeps phase separate from authoritative value") {
  Fixture f;
  const auto node =
    take(f.tree->emplace<ProgressEffect>(f.root, ProgressEffectOptions{.glyphs = PrimitiveGlyphs::ASCII}));
  ProgressEffectState state;
  state.progress.value = .25;
  state.progress.phase = .75;
  for (const auto mode : {ProgressMode::DETERMINATE, ProgressMode::INDETERMINATE, ProgressMode::SUCCEEDED,
                          ProgressMode::FAILED, ProgressMode::CANCELLED, ProgressMode::HIDDEN}) {
    state.progress.mode = mode;
    take(prepareProgressEffect(*f.tree, node, ProgressEffectPreset::LOADING_SMOOTH, state, {8, 1}));
    const auto row = pixels(f, node, {8, 1});
    CHECK(row == (mode == ProgressMode::HIDDEN          ? "        "
                  : mode == ProgressMode::SUCCEEDED     ? "########"
                  : mode == ProgressMode::INDETERMINATE ? "######.."
                                                        : "##......"));
  }
}

namespace {
bool renderRaw(portals::detail::EffectCanvas &canvas, ProgressEffectPreset preset, portals::detail::EffectInput input) {
  if (preset <= ProgressEffectPreset::LOADING_VOLUME)
    return portals::detail::renderLoadingEffect(canvas, preset, input);
  if (preset <= ProgressEffectPreset::ANIMAL_CRAB)
    return portals::detail::renderAnimalEffect(canvas, preset, input);
  if (preset <= ProgressEffectPreset::BLOOD_VIALS)
    return portals::detail::renderBloodEffect(canvas, preset, input);
  return portals::detail::renderToyEffect(canvas, preset, input);
}

std::u32string rawRow(ProgressEffectPreset preset, int width, double progress, std::uint32_t frame = 0,
                      double completion = 0) {
  std::array<portals::detail::EffectCell, 80> cells{};
  REQUIRE(width > 0);
  REQUIRE(width <= static_cast<int>(cells.size()));
  portals::detail::EffectCanvas canvas{width, 1, std::span(cells).first(static_cast<std::size_t>(width))};
  REQUIRE(renderRaw(canvas, preset, {progress, frame, completion}));
  std::u32string row(0, U' ');
  for (int x = 0; x < width; ++x)
    row += cells[static_cast<std::size_t>(x)].glyph;
  return row;
}

void checkEffectBounds(ProgressEffectPreset first, ProgressEffectPreset last) {
  constexpr std::array<CellSize, 5> SIZES{{{1, 1}, {2, 1}, {5, 1}, {26, 1}, {80, 2}}};
  constexpr char32_t SENTINEL = 0x10ffff;
  for (auto ordinal = static_cast<int>(first); ordinal <= static_cast<int>(last); ++ordinal) {
    for (const auto size : SIZES)
      for (const auto progress : {0., .5, 1.})
        for (const auto completion : {0., 1.})
          for (const auto frame : {0u, 31u, UINT32_MAX}) {
            std::array<portals::detail::EffectCell, 162> cells{};
            cells.front().glyph = SENTINEL;
            const auto count = static_cast<std::size_t>(size.width) * static_cast<std::size_t>(size.height);
            for (auto index = count + 1; index < cells.size(); ++index)
              cells[index].glyph = SENTINEL;
            portals::detail::EffectCanvas canvas{size.width, size.height, std::span(cells).subspan(1, count)};
            const auto before = allocation_test::allocations;
            allocation_test::remaining = 0;
            const auto rendered =
              renderRaw(canvas, static_cast<ProgressEffectPreset>(ordinal), {progress, frame, completion});
            allocation_test::remaining = -1;
            const bool noAllocation = before == allocation_test::allocations;
            REQUIRE(rendered);
            CHECK(noAllocation);
            CHECK(cells.front().glyph == SENTINEL);
            for (auto index = count + 1; index < cells.size(); ++index)
              CHECK(cells[index].glyph == SENTINEL);
            for (const auto &cell : canvas.cells) {
              CHECK(cell.glyph >= U' ');
              CHECK(cell.glyph <= 0x10ffff);
              const bool surrogate = cell.glyph >= 0xd800 && cell.glyph <= 0xdfff;
              CHECK_FALSE(surrogate);
            }
          }
  }
}
} // namespace

TEST_CASE("all24 LoadingState effects stay bounded and allocate no procedural storage") {
  checkEffectBounds(ProgressEffectPreset::LOADING_SMOOTH, ProgressEffectPreset::LOADING_VOLUME);
}

TEST_CASE("LoadingState independent source snapshots and tiny battery bounds") {
  CHECK(rawRow(ProgressEffectPreset::LOADING_SMOOTH, 5, .5) == U"██▌··");
  CHECK(rawRow(ProgressEffectPreset::LOADING_TRAIN, 5, 1) == U"-[##>");
  CHECK(rawRow(ProgressEffectPreset::LOADING_BATTERY, 1, 0) == U"[");
  CHECK(rawRow(ProgressEffectPreset::LOADING_BATTERY, 2, 0) == U"[]");
  CHECK(rawRow(ProgressEffectPreset::LOADING_DOMINO, 6, .5) == U"▁▁//||");
  CHECK(rawRow(ProgressEffectPreset::LOADING_CLASSIC, 6, 1) == U"[####]");
  CHECK(rawRow(ProgressEffectPreset::LOADING_PONG, 6, 0) == U"o    |");
  CHECK(rawRow(ProgressEffectPreset::LOADING_FUSE, 5, 1, 0, 0) == U"  *  ");
  CHECK(rawRow(ProgressEffectPreset::LOADING_BARCODE, 6, .5) == U"▌▏█···");
}

TEST_CASE("all10 Animal effects stay bounded without procedural allocations") {
  checkEffectBounds(ProgressEffectPreset::ANIMAL_BUNNY, ProgressEffectPreset::ANIMAL_CRAB);
}

TEST_CASE("Animal independent source snapshots and unsigned duck phase") {
  CHECK(rawRow(ProgressEffectPreset::ANIMAL_BUNNY, 5, 1, 0, 1) == U"(^.^)");
  CHECK(rawRow(ProgressEffectPreset::ANIMAL_WORM, 10, 0) == U"----o·····");
  CHECK(rawRow(ProgressEffectPreset::ANIMAL_WORM, 10, 1) == U"_____----o");
  CHECK(rawRow(ProgressEffectPreset::ANIMAL_FROG, 8, 0) == U" @     o");
  CHECK(rawRow(ProgressEffectPreset::ANIMAL_SPIDER, 10, 0) == U"ж·········");
  CHECK(rawRow(ProgressEffectPreset::ANIMAL_MOUSE, 10, 1, 0, 1) == U"    ~(_)°>");
  CHECK(rawRow(ProgressEffectPreset::ANIMAL_CRAB, 7, 1) == U"V(;,;)V");
  CHECK(rawRow(ProgressEffectPreset::ANIMAL_WORM, 1, 0) == U"-");
  CHECK(rawRow(ProgressEffectPreset::ANIMAL_DUCKS, 26, 0, 0x80000000u)[2] == U'-');
}

TEST_CASE("all6 BloodBar effects stay bounded without procedural allocations") {
  checkEffectBounds(ProgressEffectPreset::BLOOD_PULSE, ProgressEffectPreset::BLOOD_VIALS);
}

TEST_CASE("BloodBar independent source snapshots retain fractions and tiny clipping") {
  CHECK(rawRow(ProgressEffectPreset::BLOOD_PULSE, 6, 1) == UR"(__/\__)");
  CHECK(rawRow(ProgressEffectPreset::BLOOD_DRIP, 5, 0) == U"•····");
  CHECK(rawRow(ProgressEffectPreset::BLOOD_DRIP, 5, 1) == U"●●●●●");
  CHECK(rawRow(ProgressEffectPreset::BLOOD_DONOR, 12, 0) == U"[████][    ]");
  CHECK(rawRow(ProgressEffectPreset::BLOOD_DONOR, 12, 1) == U"[    ][████]");
  CHECK(rawRow(ProgressEffectPreset::BLOOD_DONOR, 5, 0) == U"[████");
  CHECK(rawRow(ProgressEffectPreset::BLOOD_STITCH, 5, .5) == U"┼┼┼──");
  CHECK(rawRow(ProgressEffectPreset::BLOOD_VEIN, 8, .5) == U"● · ────");
  CHECK(rawRow(ProgressEffectPreset::BLOOD_VIALS, 5, 1) == U"|█| |");
}

TEST_CASE("all10 Toy effects stay bounded without procedural allocations") {
  checkEffectBounds(ProgressEffectPreset::TOY_JINGLEBELLS, ProgressEffectPreset::TOY_PRESENTS);
}

TEST_CASE("Toy independent dot coordinates and complete tiny-plane projection") {
  using namespace portals::detail;
  std::array<EffectCell, 44> cells{};
  EffectCanvas canvas{22, 2, cells};
  REQUIRE(renderToyEffect(canvas, ProgressEffectPreset::TOY_TREES, {0, 0, 0}));
  CHECK(cells[23].glyph == 0x2880);
  CHECK(cells[23].tone == EffectTone::DIM);
  cells = {};
  REQUIRE(renderToyEffect(canvas, ProgressEffectPreset::TOY_TREES, {1, 0, 0}));
  CHECK(cells[3].glyph == 0x28e7);
  CHECK(cells[3].tone == EffectTone::NORMAL);
  cells = {};
  REQUIRE(renderToyEffect(canvas, ProgressEffectPreset::TOY_CANDYCANE, {0, 0, 0}));
  CHECK(cells[23].glyph == 0x28f6);
  CHECK(cells[23].tone == EffectTone::DIM);
  cells = {};
  REQUIRE(renderToyEffect(canvas, ProgressEffectPreset::TOY_CANDYCANE, {1, 0, 0}));
  CHECK(cells[23].glyph == 0x28f6);
  CHECK(cells[23].tone == EffectTone::NORMAL);
  CHECK(cells[24].tone == EffectTone::RED);
  std::array<EffectCell, 1> tiny{};
  EffectCanvas small{1, 1, tiny};
  REQUIRE(renderToyEffect(small, ProgressEffectPreset::TOY_SLEIGH, {1, 0, 0}));
  CHECK(((tiny[0].glyph - 0x2800) & 0x80) != 0);
  tiny = {};
  REQUIRE(renderToyEffect(small, ProgressEffectPreset::TOY_TREES, {0, 0, 0}));
  CHECK(tiny[0].glyph == 0x28c0);
  tiny = {};
  REQUIRE(renderToyEffect(small, ProgressEffectPreset::TOY_REINDEER, {1, 0, 0}));
  CHECK(tiny[0].tone == EffectTone::RED);
  CHECK(tiny[0].glyph == 0x2810);
}

TEST_CASE("progress glyph fallback honors the full ambiguous-width policy") {
  const WidthPolicy policy{.ambiguous = AmbiguousWidth::WIDE};
  REQUIRE(take(GraphemeText::from("█", policy)).measure() == 2);
  Fixture f;
  const auto surface = take(f.tree->emplace<ProgressEffect>(f.root, ProgressEffectOptions{.widthPolicy = policy}));
  ProgressEffectState state;
  state.progress.value = .5;
  take(prepareProgressEffect(*f.tree, surface, ProgressEffectPreset::LOADING_SMOOTH, state, {8, 1}));
  CHECK(pixels(f, surface, {8, 1}, policy) == "####....");
}

TEST_CASE("progress animation freezes only the reference tick for reduced and terminal states") {
  Fixture f;
  const auto surface = take(f.tree->emplace<ProgressEffect>(f.root));
  ProgressEffectState state;
  state.progress.value = .5;
  take(prepareProgressEffect(*f.tree, surface, ProgressEffectPreset::LOADING_WATER, state, {12, 1}));
  const auto stationary = pixels(f, surface, {12, 1});
  state.frame = 10;
  take(prepareProgressEffect(*f.tree, surface, ProgressEffectPreset::LOADING_WATER, state, {12, 1}));
  CHECK(pixels(f, surface, {12, 1}) != stationary);
  state.reducedMotion = true;
  take(prepareProgressEffect(*f.tree, surface, ProgressEffectPreset::LOADING_WATER, state, {12, 1}));
  CHECK(pixels(f, surface, {12, 1}) == stationary);
  state.reducedMotion = false;
  state.progress.mode = ProgressMode::FAILED;
  take(prepareProgressEffect(*f.tree, surface, ProgressEffectPreset::LOADING_WATER, state, {12, 1}));
  CHECK(pixels(f, surface, {12, 1}) == stationary);
}
