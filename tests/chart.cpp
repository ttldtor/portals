// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <cmath>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <limits>
#include <portals/canvas.hpp>
#include <portals/chart.hpp>
#include <portals/chart_surfaces.hpp>
#include <portals/layout.hpp>
#include <portals/style.hpp>
#include <portals/ui_chart_surfaces.hpp>
#include <portals/ui_mount.hpp>
#include <portals/virtual_table.hpp>
#include <set>
#include <source_location>
#include <stdexcept>
#include <utility>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#else
#  include <unistd.h>
#endif

namespace allocation_test {
thread_local std::ptrdiff_t remaining{-1};
thread_local void (*hook)(void *){};
thread_local void *hookContext{};
const char *scenario = "startup";
std::size_t budget{};
#ifdef _WIN32
void *failureFrames[32]{};
USHORT failureFrameCount{};
#endif

void writeDiagnostic(const char *text, std::size_t length) noexcept {
#ifdef _WIN32
  DWORD written{};
  WriteFile(GetStdHandle(STD_ERROR_HANDLE), text, static_cast<DWORD>(length), &written, nullptr);
#else
  (void)::write(STDERR_FILENO, text, length);
#endif
}

void writeNumber(std::size_t value, unsigned base = 10) noexcept {
  constexpr char DIGITS[] = "0123456789abcdef";
  char text[3 * sizeof(std::size_t)]{};
  auto position = sizeof(text);

  do {
    text[--position] = DIGITS[value % base];
    value /= base;
  } while (value != 0);

  writeDiagnostic(text + position, sizeof(text) - position);
}

[[noreturn]] void terminateDiagnostic() noexcept {
  constexpr char PREFIX[] = "Chart: terminate; fault budget=";
  writeDiagnostic(PREFIX, sizeof(PREFIX) - 1);
  writeNumber(budget);
  writeDiagnostic("; scenario=", 11);
  std::size_t length{};

  while (scenario[length]) {
    ++length;
  }

  writeDiagnostic(scenario, length);
  writeDiagnostic("\n", 1);
#ifdef _WIN32
  const auto module = reinterpret_cast<std::size_t>(GetModuleHandleW(nullptr));

  for (USHORT index = 0; index < failureFrameCount; ++index) {
    writeDiagnostic("last allocation RVA=0x", 22);
    writeNumber(reinterpret_cast<std::size_t>(failureFrames[index]) - module, 16);
    writeDiagnostic("\n", 1);
  }
#endif
  std::_Exit(EXIT_FAILURE);
}
} // namespace allocation_test

void *operator new(std::size_t size) {
  if (const auto callback = std::exchange(allocation_test::hook, nullptr)) {
    callback(allocation_test::hookContext);
  }

  if (allocation_test::remaining == 0) {
#ifdef _WIN32
    allocation_test::failureFrameCount = CaptureStackBackTrace(0, 32, allocation_test::failureFrames, nullptr);
#endif
    throw std::bad_alloc();
  }

  if (allocation_test::remaining > 0) {
    --allocation_test::remaining;
  }

  if (void *value = std::malloc(size ? size : 1)) {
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

// Match the renderer's nothrow temporary allocations to the same fixture allocator.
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
int failures{};

void check(bool value, const char *message) {
  if (!value) {
    std::cerr << message << '\n';
    ++failures;
  }
}

template <class T, class E>
T take(std::expected<T, E> result, std::source_location origin = std::source_location::current()) {
  if (!result) {
    std::cerr << "fixture failure at chart.cpp:" << origin.line();

    if constexpr (std::is_enum_v<E>) {
      std::cerr << " cause=" << static_cast<int>(result.error());
    }

    std::cerr << '\n';
    std::abort();
  }

  if constexpr (!std::is_void_v<T>) {
    return std::move(*result);
  }
}

struct Sink : PaintContext {
  std::vector<RenderCommand> commands;

  std::expected<void, TreeError> submit(std::span<const RenderCommand> values) override {
    for (const auto &value : values) {
      commands.push_back(value);
    }

    return {};
  }
};

CellStyle ink() {
  CellStyle value;
  value.background = RgbColor{10, 220, 30};

  return value;
}

std::set<std::pair<int, int>> pixels(const CellBuffer &buffer) {
  std::set<std::pair<int, int>> result;

  for (int y = 0; y < buffer.size().height; ++y) {
    for (int x = 0; x < buffer.size().width; ++x) {
      if (take(buffer.at({x, y})).style.background) {
        result.emplace(x, y);
      }
    }
  }

  return result;
}

void canvasOracle() {
  const auto clip = take(CellRect::from({1, 1}, {5, 4}));

  for (int x = -3; x < 9; ++x) {
    for (int y = -3; y < 9; ++y) {
      Sink sink;

      Canvas canvas(sink, clip);
      take(canvas.line({-2, 2}, {x, y}, ink()));
      std::set<std::pair<int, int>> expected;
      const int steps = std::max(std::abs(x + 2), std::abs(y - 2));

      for (int i = 0; i <= steps; ++i) {
        const double t = steps ? static_cast<double>(i) / steps : 0;
        const int px = static_cast<int>(std::lround(-2 + (x + 2) * t));
        const int py = static_cast<int>(std::lround(2 + (y - 2) * t));

        if (px >= 1 && px < 6 && py >= 1 && py < 5) {
          expected.emplace(px, py);
        }
      }

      auto frame = take(renderFullFrame({8, 7}, sink.commands));
      check(pixels(frame) == expected, "Canvas matches independent unbounded DDA then clipping oracle");
    }
  }

  Sink sink;

  Canvas canvas(sink, clip);
  take(canvas.line({std::numeric_limits<int>::min(), 2}, {std::numeric_limits<int>::max(), 2}, ink()));
  check(sink.commands.size() == 5, "huge offscreen line visits only visible dominant coordinates");
}

void bucket() {
  OhlcBucket value;
  check(!value.value(), "empty bucket has no candle");

  for (double tick : {10., 30., 2., 20.}) {
    check(value.add(tick), "finite tick accepted");
  }

  const auto bar = value.value();
  check(bar && bar->open == 10 && bar->high == 30 && bar->low == 2 && bar->close == 20,
        "bucket keeps first open, max high, min low and last close");
  check(!value.add(std::numeric_limits<double>::infinity()), "nonfinite tick rejected explicitly");
  check(value.value() && value.value()->close == 20, "rejected tick leaves domain aggregate unchanged");
  value.reset();
  check(!value.value(), "reset begins the next domain bucket");
}

struct Page : ModelSnapshot<Ohlc> {
  std::vector<ModelRow<Ohlc>> data;
  mutable std::size_t reads{};

  Page(std::uint64_t revision, std::vector<ModelRow<Ohlc>> rows, std::uint64_t total = 0)
      : ModelSnapshot(revision, total ? total : rows.size()), data(std::move(rows)) {
  }

  ModelRows<Ohlc> read(RowRange range) const override {
    reads += range.count;

    if (range.first > data.size() || range.count > data.size() - range.first) {
      return {};
    }

    return {RangeState::READY, std::span(data).subspan(static_cast<std::size_t>(range.first), range.count), {}};
  }
};

struct Fixture {
  std::unique_ptr<Scheduler> scheduler = take(Scheduler::create());
  std::unique_ptr<WidgetTree> tree = take(WidgetTree::create(*scheduler));
  Node<Widget> root = take(tree->root());
};

CellBuffer draw(Fixture &f, Node<Chart<Ohlc>> node, CellSize size) {
  std::optional<CellBuffer> result;
  take(f.tree->frame([&] {
    take(f.tree->arrange(f.root, take(CellRect::from({}, size)), take(CellRect::from({}, size))));
    take(f.tree->arrange(node, take(CellRect::from({}, size)), take(CellRect::from({}, size))));
    Sink sink;
    take(f.tree->paint(node, sink));
    result.emplace(take(renderFullFrame(size, sink.commands)));
  }));

  return std::move(*result);
}

void charts() {
  Fixture f;

  auto page = std::make_shared<Page>(1, std::vector<ModelRow<Ohlc>>{{{1, 1}, {1, 4, 0, 3}}, {{2, 1}, {3, 4, 1, 2}}});
  auto model = take(Model<Ohlc>::create(*f.tree, f.root, page));
  ChartOptions options;
  options.mode = ChartMode::CANDLES;
  options.rising = ink();
  options.falling = ink();
  options.line = ink();
  options.y_range = ChartRange{0, 4};

  auto chart = take(f.tree->emplace<Chart<Ohlc>>(
    f.root, take(model->openRange()),
    [](const Ohlc &v) {
      return std::optional{v};
    },
    options));

  const auto pin = take(model->pin());
  take(prepareChart(*f.tree, chart, pin, {5, 5}));

  auto rendered = draw(f, chart, {5, 5});
  check(take(rendered.at({0, 0})).glyph == "|" && take(rendered.at({0, 2})).glyph == "#",
        "candle distinguishes wick and open-close body");
  check(pixels(rendered) ==
          std::set<std::pair<int, int>>{{0, 0}, {0, 1}, {0, 2}, {0, 3}, {0, 4}, {1, 0}, {1, 1}, {1, 2}, {1, 3}},
        "candles render exact high-low columns");
  check(page->reads == 2, "chart reads only visible domain rows");
}

void barAndOhlcGeometry() {
  Fixture f;

  auto page =
    std::make_shared<Page>(1, std::vector<ModelRow<Ohlc>>{{{1, 1}, {2, 2, 2, 2}}, {{2, 1}, {-2, -2, -2, -2}}});
  auto model = take(Model<Ohlc>::create(*f.tree, f.root, page));
  ChartOptions bars;

  bars.mode = ChartMode::BARS;
  bars.y_range = ChartRange{-2, 2};
  bars.rising = ink();
  bars.falling = ink();

  auto chart = take(f.tree->emplace<Chart<Ohlc>>(
    f.root, take(model->openRange()),
    [](const Ohlc &value) {
      return std::optional{value};
    },
    bars));
  auto prepared = prepareChart(*f.tree, chart, take(model->pin()), {2, 5});

  check(bool(prepared), "bar mode accepts bounded model preparation");

  if (prepared) {
    check(pixels(draw(f, chart, {2, 5})) ==
            std::set<std::pair<int, int>>{{0, 0}, {0, 1}, {0, 2}, {1, 2}, {1, 3}, {1, 4}},
          "positive and negative bars meet at zero without a high-low wick");
  }

  auto prices = std::make_shared<Page>(1, std::vector<ModelRow<Ohlc>>{{{1, 1}, {1, 4, 0, 3}}, {{2, 1}, {3, 4, 0, 1}}});
  auto priceModel = take(Model<Ohlc>::create(*f.tree, f.root, prices));
  ChartOptions ohlc;

  ohlc.mode = ChartMode::OHLC;
  ohlc.y_range = ChartRange{0, 4};
  ohlc.rising = ink();
  ohlc.falling = ink();

  auto ticks = take(f.tree->emplace<Chart<Ohlc>>(
    f.root, take(priceModel->openRange()),
    [](const Ohlc &value) {
      return std::optional{value};
    },
    ohlc));
  prepared = prepareChart(*f.tree, ticks, take(priceModel->pin()), {6, 5});
  check(bool(prepared), "OHLC mode accepts bounded model preparation");

  if (prepared) {
    const auto rendered = draw(f, ticks, {6, 5});

    check(take(rendered.at({1, 0})).glyph == "|" && take(rendered.at({0, 3})).glyph == "-" &&
            take(rendered.at({2, 1})).glyph == "-" && take(rendered.at({3, 1})).glyph == "-" &&
            take(rendered.at({5, 3})).glyph == "-",
          "OHLC distinguishes high-low stem, left open and right close ticks");
    check(take(rendered.at({0, 0})).glyph == " " && prices->reads == 2,
          "OHLC reserves three cells per bucket and reads only the visible consecutive records");
  }
}

void columnBoundsAndScale() {
  Fixture f;

  auto page =
    std::make_shared<Page>(1, std::vector<ModelRow<Ohlc>>{{{1, 1}, {0, 100, -100, 3}}, {{2, 1}, {1, 2, 0, 1}}});
  auto model = take(Model<Ohlc>::create(*f.tree, f.root, page));
  ChartOptions options;

  options.mode = ChartMode::BARS;
  options.column_width = 2;
  options.candle_gap = 1;
  options.rising = ink();

  auto bars = take(f.tree->emplace<Chart<Ohlc>>(
    f.root, take(model->openRange()),
    [](const Ohlc &value) {
      return std::optional{value};
    },
    options));
  take(prepareChart(*f.tree, bars, take(model->pin()), {2, 4}));
  const auto rendered = draw(f, bars, {2, 4});

  check(pixels(rendered).size() == 8 && page->reads == 1,
        "bar auto scale uses close and zero, excludes high-low, and fills configured visible width");

  options.mode = ChartMode::OHLC;
  options.column_width = std::numeric_limits<std::int32_t>::max();
  options.candle_gap = std::numeric_limits<std::int32_t>::max();
  options.y_range = ChartRange{-2, 2};

  auto huge = take(f.tree->emplace<Chart<Ohlc>>(
    f.root, take(model->openRange()),
    [](const Ohlc &value) {
      return std::optional{value};
    },
    options));
  take(prepareChart(*f.tree, huge, take(model->pin()), {3, 5}));
  const auto partial = draw(f, huge, {3, 5});

  check(pixels(partial) == std::set<std::pair<int, int>>{{0, 2}, {1, 2}, {2, 2}},
        "huge OHLC width clips left open tick before narrowing and never relocates offscreen stem");
  check(page->reads == 2, "huge width plus gap still requests only one bounded bucket");

  options.column_width = 0;
  auto invalid = take(f.tree->emplace<Chart<Ohlc>>(
    f.root, take(model->openRange()),
    [](const Ohlc &value) {
      return std::optional{value};
    },
    options));
  const auto rejected = prepareChart(*f.tree, invalid, take(model->pin()), {3, 5});

  check(!rejected && rejected.error() == TreeError::INVALID_ARGUMENT && page->reads == 2,
        "nonpositive column width is rejected before provider reads");

  options.mode = ChartMode::LINE;
  options.column_width = 3;
  options.y_range = ChartRange{0, 3};
  auto line = take(f.tree->emplace<Chart<Ohlc>>(
    f.root, take(model->openRange()),
    [](const Ohlc &value) {
      return std::optional{value};
    },
    options));
  take(prepareChart(*f.tree, line, take(model->pin()), {4, 4}));
  const auto connected = draw(f, line, {4, 4});

  check(take(connected.at({0, 0})).glyph == "*" && take(connected.at({3, 2})).glyph == "*",
        "line point spacing connects consecutive records and continues to ignore candle gap");
}

void ohlcTicksClipIndependently() {
  Fixture f;

  auto page =
    std::make_shared<Page>(1, std::vector<ModelRow<Ohlc>>{{{1, 1}, {10, 15, -15, -10}}, {{2, 1}, {0, 2, -2, 1}}});
  auto model = take(Model<Ohlc>::create(*f.tree, f.root, page));
  ChartOptions options;

  options.mode = ChartMode::OHLC;
  options.y_range = ChartRange{-2, 2};
  options.rising = ink();
  options.falling = ink();

  auto chart = take(f.tree->emplace<Chart<Ohlc>>(
    f.root, take(model->openRange()),
    [](const Ohlc &value) {
      return std::optional{value};
    },
    options));
  take(prepareChart(*f.tree, chart, take(model->pin()), {4, 5}));
  const auto rendered = draw(f, chart, {4, 5});

  check(take(rendered.at({0, 0})).glyph == " " && take(rendered.at({2, 4})).glyph == " " &&
          take(rendered.at({1, 0})).glyph == "|" && take(rendered.at({1, 4})).glyph == "|",
        "offscale open-close do not turn into false boundary ticks while crossing stem remains");
  check(take(rendered.at({3, 2})).glyph == "-" && page->reads == 2,
        "last partially visible OHLC bucket retains its true left open tick");
}

void preparedBrushOwnership() {
  Fixture f;

  auto page = std::make_shared<Page>(1, std::vector<ModelRow<Ohlc>>{{{1, 1}, {1, 4, 0, 3}}});
  auto model = take(Model<Ohlc>::create(*f.tree, f.root, page));
  auto profile = std::make_shared<ChartBrushes>();
  ChartOptions options;

  profile->body = ":";
  options.mode = ChartMode::CANDLES;
  options.y_range = ChartRange{0, 4};
  options.brushes = profile;

  auto chart = take(f.tree->emplace<Chart<Ohlc>>(
    f.root, take(model->openRange()),
    [](const Ohlc &value) {
      return std::optional{value};
    },
    options));
  take(prepareChart(*f.tree, chart, take(model->pin()), {1, 5}));
  profile->body = "two";
  const auto before = draw(f, chart, {1, 5});

  check(take(before.at({0, 2})).glyph == ":", "paint uses owning prepared glyphs after caller profile mutation");
  const auto rejected = prepareChart(*f.tree, chart, take(model->pin()), {1, 5});

  check(!rejected && rejected.error() == TreeError::INVALID_ARGUMENT,
        "multi-grapheme custom brush is rejected during preparation");
  check(take(draw(f, chart, {1, 5}).at({0, 2})).glyph == ":",
        "invalid replacement brush preserves the last valid prepared presentation");

  for (const auto invalid : {"", "界"}) {
    profile->body = invalid;
    check(!detail::chartGlyphs({}, ChartGlyphSet::ASCII, profile.get()),
          "empty and two-cell custom brushes fail before paint");
  }

  const auto heavy = take(detail::chartGlyphs({}, ChartGlyphSet::BLOCKS));
  const auto portable = take(detail::chartGlyphs({.ambiguous = AmbiguousWidth::WIDE}, ChartGlyphSet::BLOCKS));

  check(heavy.wick.bytes() == "┃" && heavy.body.bytes() == "▓" && heavy.tick.bytes() == "━",
        "heavy built-in profile changes stem, body and ticks");
  check(portable.wick.bytes() == "|" && portable.body.bytes() == "#" && portable.tick.bytes() == "-",
        "heavy ambiguous-wide profile falls back consistently to ASCII");
}

void projectedLayersStageTogether() {
  Fixture f;

  auto page = std::make_shared<Page>(
    1, std::vector<ModelRow<Ohlc>>{{{1, 1}, {1, 2, 0, 1}}, {{2, 1}, {2, 3, 1, 2}}, {{3, 1}, {3, 4, 2, 3}}});
  auto model = take(Model<Ohlc>::create(*f.tree, f.root, page));
  ChartOptions options;

  options.resolution = ChartResolution::SUBCELL;
  options.glyph_set = ChartGlyphSet::BOX_DRAWING;
  options.y_range = ChartRange{0, 4};
  std::size_t traces{}, colors{};
  bool reject{};
  bool rejectTrace{};
  std::vector<ChartTrace<Ohlc>> layers{{[&](const Ohlc &v) {
                                          ++traces;

                                          if (rejectTrace) {
                                            throw std::runtime_error("rejected trace projection");
                                          }

                                          return std::optional{v.close + 0.5};
                                        },
                                        {RgbColor{90, 80, 170}, {}, false, false, false}}};

  auto chart = take(f.tree->emplace<Chart<Ohlc>>(
    f.root, take(model->openRange()),
    [](const Ohlc &v) {
      return std::optional{v};
    },
    options, DEFAULT_VIEWPORT_POLICY, std::move(layers),
    [&](const Ohlc &) {
      ++colors;

      if (reject) {
        throw std::runtime_error("rejected color projection");
      }

      return ink();
    }));
  take(prepareChart(*f.tree, chart, take(model->pin()), {3, 5}));
  const auto before = draw(f, chart, {3, 5});

  check(traces == 3 && colors == 3, "each extra projection visits only the prepared model range");
  (void)draw(f, chart, {3, 5});
  check(traces == 3 && colors == 3, "repaint never invokes trace or color projectors");
  for (const bool failTrace : {false, true}) {
    reject = !failTrace;
    rejectTrace = failTrace;
    const auto failed = prepareChart(*f.tree, chart, take(model->pin()), {3, 5});

    check(!failed && failed.error() == TreeError::CALLBACK_FAILED, "projection failure is typed before publication");
    const auto retained = draw(f, chart, {3, 5});

    for (int y = 0; y < 5; ++y) {
      for (int x = 0; x < 3; ++x) {
        const auto a = take(before.at({x, y}));
        const auto b = take(retained.at({x, y}));

        check(a.glyph == b.glyph && a.style == b.style, "failed plot staging retains all old glyphs and styles");
      }
    }
  }

  options.max_prepared_cells = 1;
  const auto reads = page->reads;
  auto bounded = take(f.tree->emplace<Chart<Ohlc>>(
    f.root, take(model->openRange()),
    [](const Ohlc &v) {
      return std::optional{v};
    },
    options));
  const auto refused = prepareChart(*f.tree, bounded, take(model->pin()), {3, 5});

  check(!refused && refused.error() == TreeError::INVALID_ARGUMENT && page->reads == reads,
        "oversized fine viewport is refused before provider reads");
}

void themedChartBackground(bool fine = false) {
  Fixture f;
  auto page = std::make_shared<Page>(1, std::vector<ModelRow<Ohlc>>{{{1, 1}, {1, 4, 0, 3}}});
  auto model = take(Model<Ohlc>::create(*f.tree, f.root, page));
  ChartOptions options;

  options.mode = ChartMode::CANDLES;

  if (fine) {
    options.resolution = ChartResolution::SUBCELL;
    options.glyph_set = ChartGlyphSet::BOX_DRAWING;
  }
  options.background.background = RgbColor{12, 13, 14};

  auto chart = take(f.tree->emplace<Chart<Ohlc>>(
    f.root, take(model->openRange()),
    [](const Ohlc &value) {
      return std::optional{value};
    },
    options));
  StyleEngine styles(*f.tree);

  take(styles.bind(chart, {.type = "Chart"}));
  take(prepareChart(*f.tree, chart, take(model->pin()), {5, 5}));

  auto verify = [&](RgbColor expected) {
    const auto frame = draw(f, chart, {5, 5});

    for (int y = 0; y < 5; ++y) {
      for (int x = 0; x < 5; ++x) {
        check(take(frame.at({x, y})).style.background == expected,
              "chart blank cells, wick and body share the current themed background");
      }
    }

    check(take(frame.at({0, 2})).style.foreground == options.rising.foreground,
          "theme preserves semantic rising candle color");
  };

  verify({12, 13, 14});
  take(styles.replace(modernTheme()));
  verify(resolveStyle(modernTheme(), {.type = "Chart"}).normal.background.value());
  take(styles.replace(turboTheme()));
  verify(resolveStyle(turboTheme(), {.type = "Chart"}).normal.background.value());
  check(page->reads == 1, "theme replacement repaints without reading the provider again");

  options.rising.background = RgbColor{80, 20, 40};

  auto custom = take(f.tree->emplace<Chart<Ohlc>>(
    f.root, take(model->openRange()),
    [](const Ohlc &value) {
      return std::optional{value};
    },
    options));

  take(styles.bind(custom, {.type = "Chart"}));
  take(prepareChart(*f.tree, custom, take(model->pin()), {5, 5}));

  const auto customFrame = draw(f, custom, {5, 5});

  check(take(customFrame.at({0, 2})).style.background == options.rising.background,
        "an explicit series background overrides the plot background");
}

void readableCandleGlyphs() {
  const auto unicode = take(detail::chartGlyphs({}, ChartGlyphSet::BOX_DRAWING));

  check(unicode.wick.bytes() == "\xe2\x94\x82" && unicode.body.bytes() == "\xe2\x96\x88" &&
          unicode.doji.bytes() == "\xe2\x94\x81",
        "Unicode candles use thin wicks, solid bodies and horizontal doji");

  const auto ascii = take(detail::chartGlyphs({}, ChartGlyphSet::ASCII));
  const auto wide = take(detail::chartGlyphs({.ambiguous = AmbiguousWidth::WIDE}, ChartGlyphSet::BOX_DRAWING));

  check(ascii.wick.bytes() == "|" && ascii.body.bytes() == "#", "ASCII candles retain portable brushes");
  check(wide.wick.bytes() == "|" && wide.body.bytes() == "#", "wide Unicode brushes fall back to one-cell ASCII");

  Fixture f;
  auto page = std::make_shared<Page>(
    1, std::vector<ModelRow<Ohlc>>{
         {{1, 1}, {1, 4, 0, 3}}, {{2, 1}, {3, 4, 0, 1}}, {{3, 1}, {2, 4, 0, 2}}, {{4, 1}, {100, 100, 100, 100}}});
  auto model = take(Model<Ohlc>::create(*f.tree, f.root, page));
  ChartOptions options;

  options.mode = ChartMode::CANDLES;
  options.glyph_set = ChartGlyphSet::BOX_DRAWING;
  options.candle_gap = 1;

  auto chart = take(f.tree->emplace<Chart<Ohlc>>(
    f.root, take(model->openRange()),
    [](const Ohlc &value) {
      return std::optional{value};
    },
    options));

  take(prepareChart(*f.tree, chart, take(model->pin()), {5, 5}));

  const auto frame = draw(f, chart, {5, 5});

  check(take(frame.at({0, 0})).glyph == unicode.wick.bytes() && take(frame.at({0, 2})).glyph == unicode.body.bytes() &&
          take(frame.at({4, 2})).glyph == unicode.doji.bytes(),
        "Unicode brushes reach retained candle painting, including doji");
  check(take(frame.at({2, 2})).style.foreground == options.falling.foreground,
        "falling candles retain their independent color");
  check(take(frame.at({1, 2})).glyph == " " && take(frame.at({3, 2})).glyph == " " && page->reads == 3,
        "candle gaps stay blank and reduce the visible consecutive domain range");
}

void candleSpacingBounds() {
  Fixture f;
  auto page = std::make_shared<Page>(
    1, std::vector<ModelRow<Ohlc>>{{{1, 1}, {1, 4, 0, 3}}, {{2, 1}, {3, 4, 0, 1}}, {{3, 1}, {2, 4, 0, 2}}});
  auto model = take(Model<Ohlc>::create(*f.tree, f.root, page));

  auto create = [&](std::int32_t gap, ChartMode mode = ChartMode::CANDLES) {
    ChartOptions options;

    options.mode = mode;
    options.candle_gap = gap;

    return take(f.tree->emplace<Chart<Ohlc>>(
      f.root, take(model->openRange()),
      [](const Ohlc &value) {
        return std::optional{value};
      },
      options));
  };

  const auto invalid = create(-1);
  const auto rejected = prepareChart(*f.tree, invalid, take(model->pin()), {3, 5});

  check(!rejected && rejected.error() == TreeError::INVALID_ARGUMENT && page->reads == 0,
        "negative candle spacing is rejected before provider access");

  const auto widest = create(std::numeric_limits<std::int32_t>::max());

  take(prepareChart(*f.tree, widest, take(model->pin()), {std::numeric_limits<std::int32_t>::max(), 1}));
  check(page->reads == 1, "maximum viewport and gap compute one visible candle without overflow");
  take(prepareChart(*f.tree, widest, take(model->pin()), {0, 5}));
  check(page->reads == 1, "zero-width chart does not read a domain bucket");

  const auto line = create(std::numeric_limits<std::int32_t>::max(), ChartMode::LINE);

  take(prepareChart(*f.tree, line, take(model->pin()), {3, 5}));
  take(f.tree->read(line, [&](const auto &view) {
    check(view.visibleRange() == RowRange{0, 3}, "line mode ignores candle spacing");
  }));
}
} // namespace

namespace {
void edgeCasesAndOwnership() {
  Fixture f;

  const auto nan = std::numeric_limits<double>::quiet_NaN();
  auto page = std::make_shared<Page>(1,
                                     std::vector<ModelRow<Ohlc>>{{{1, 1}, {0, 0, 0, 0}},
                                                                 {{2, 1}, {2, 2, 2, 2}},
                                                                 {{3, 1}, {nan, nan, nan, nan}},
                                                                 {{4, 1}, {4, 4, 4, 4}},
                                                                 {{5, 1}, {4, 4, 4, 4}}},
                                     1000000);

  auto model = take(Model<Ohlc>::create(*f.tree, f.root, page));
  ChartOptions options;
  options.line = ink();
  options.y_range = ChartRange{0, 4};
  int accesses{};
  bool throwing{};

  auto chart = take(f.tree->emplace<Chart<Ohlc>>(
    f.root, take(model->openRange()),
    [&](const Ohlc &v) {
      ++accesses;

      if (throwing) {
        throw std::runtime_error("projection failure");
      }

      return std::optional{v};
    },
    options));

  auto pin = take(model->pin());
  take(prepareChart(*f.tree, chart, pin, {5, 5}));
  check(page->reads == 5 && accesses == 5, "million logical rows only read five visible buckets");

  auto frame = draw(f, chart, {5, 5});
  check(pixels(frame) == std::set<std::pair<int, int>>{{0, 4}, {1, 3}, {1, 2}, {3, 0}, {4, 0}},
        "line exact raster leaves NaN gap disconnected");
  check(page->reads == 5 && accesses == 5, "paint never reads model or invokes accessor");
  throwing = true;

  auto failure = prepareChart(*f.tree, chart, pin, {4, 4});
  check(!failure && failure.error() == TreeError::CALLBACK_FAILED, "projection exception is observable");
  check(pixels(draw(f, chart, {5, 5})) == pixels(frame), "failed prepare preserves old viewport and presentation");
  throwing = false;

  auto other_page = std::make_shared<Page>(1, std::vector<ModelRow<Ohlc>>{{{1, 1}, {9, 9, 9, 9}}});
  auto other = take(Model<Ohlc>::create(*f.tree, f.root, other_page));

  const auto before = accesses;
  failure = prepareChart(*f.tree, chart, take(other->pin()), {5, 5});
  check(!failure && failure.error() == TreeError::STALE_NODE && other_page->reads == 0 && before == accesses,
        "foreign pin fails before read/projection");
  ChartOptions automatic;
  automatic.line = ink();

  auto single_chart = take(f.tree->emplace<Chart<Ohlc>>(
    f.root, take(model->openRange()),
    [](const Ohlc &v) {
      return std::optional{v};
    },
    automatic));

  auto publish = [&](std::uint64_t revision, std::vector<ModelRow<Ohlc>> data) {
    take(model->publisher().publish(std::make_shared<Page>(revision, std::move(data))));
    take(f.scheduler->dispatch());
    take(prepareChart(*f.tree, single_chart, take(model->pin()), {2, 5}));
  };
  publish(2, {{{1, 1}, {3, 3, 3, 3}}});
  check(pixels(draw(f, single_chart, {2, 5})) == std::set<std::pair<int, int>>{{0, 2}},
        "single/degenerate sample centers vertically");
  publish(3, {});
  check(pixels(draw(f, single_chart, {2, 5})).empty(), "empty model renders blank");

  const auto extreme = std::numeric_limits<double>::max();
  publish(4, {{{1, 1}, {-extreme, -extreme, -extreme, -extreme}}, {{2, 1}, {extreme, extreme, extreme, extreme}}});
  frame = draw(f, single_chart, {2, 5});
  check(pixels(frame).contains({0, 4}) && pixels(frame).contains({1, 0}),
        "opposite extreme finite doubles normalize safely");
  take(prepareChart(*f.tree, chart, take(model->pin()), {2, 5}));
  frame = draw(f, chart, {2, 5});
  check(pixels(frame) == std::set<std::pair<int, int>>{{1, 0}, {1, 1}, {1, 2}, {1, 3}, {1, 4}},
        "finite segment crossing explicit range has exact clipped cells");
  const auto tiny = std::numeric_limits<double>::denorm_min();
  publish(5, {{{1, 1}, {-tiny, -tiny, -tiny, -tiny}}, {{2, 1}, {tiny, tiny, tiny, tiny}}});
  frame = draw(f, single_chart, {2, 5});
  check(pixels(frame).contains({0, 4}) && pixels(frame).contains({1, 0}), "subnormal scale retains both extrema");
  take(prepareChart(*f.tree, single_chart, take(model->pin()), {2, 0}));
  check(pixels(draw(f, single_chart, {2, 0})).empty(), "zero height paints no cells");
  take(f.tree->remove(single_chart));
  check(!prepareChart(*f.tree, single_chart, take(model->pin()), {2, 5}), "removed chart rejects stale handle");
}

// Application-owned forwarding, shared by the cadence and saturation examples.
std::expected<void, SchedulerError> forwardLatest(const Publisher<ModelSnapshot<Ohlc>> &publisher,
                                                  std::shared_ptr<const ModelSnapshot<Ohlc>> &pending) {
  if (!pending) {
    return {};
  }

  auto result = publisher.publish(pending);

  if (!result) {
    return std::unexpected(result.error());
  }

  pending.reset();

  return {};
}

void retainedLatestSurvivesSaturation() {
  for (bool superseded : {false, true}) {
    auto scheduler = take(Scheduler::create({.data_capacity = 1, .data_budget = 1}));
    auto tree = take(WidgetTree::create(*scheduler));
    auto root = take(tree->root());
    auto initial = std::make_shared<Page>(1, std::vector<ModelRow<Ohlc>>{{{1, 1}, {1, 1, 1, 1}}});
    auto model = take(Model<Ohlc>::create(*tree, root, initial));
    auto scope = take(scheduler->makeScope());
    auto filler = take(scheduler->connect<int>(scope, [](auto) {
    }));
    std::shared_ptr<const ModelSnapshot<Ohlc>> pending_latest;
    auto ingress = take(scheduler->connect<ModelSnapshot<Ohlc>>(
      scope,
      [&](auto snapshot) {
        pending_latest = std::move(snapshot);
      },
      SchedulerLane::DATA, SchedulerOverflow::REPLACE_LATEST));
    OhlcBucket bucket;

    for (double tick : {10., 30., 2., 20.}) {
      check(bucket.add(tick), "every tick precedes saturated display ingress");
    }

    auto latest = std::make_shared<Page>(2, std::vector<ModelRow<Ohlc>>{{{1, 1}, *bucket.value()}});
    std::weak_ptr<const Page> latest_owner = latest;

    take(ingress.publisher.publish(latest));
    latest.reset();
    take(scheduler->dispatch());
    // Deterministically emulate another producer taking the freed queue slot before forwarding.
    take(filler.publisher.publish(std::make_shared<const int>(7)));

    auto refused = forwardLatest(model->publisher(), pending_latest);

    check(!refused && refused.error() == SchedulerError::WOULD_BLOCK, "saturated model queue rejects forwarding");
    check(pending_latest && !latest_owner.expired(), "failed forwarding retains the sole latest snapshot owner");
    take(scheduler->dispatch());

    if (superseded) {
      check(bucket.add(5), "new snapshot includes the next tick in the same domain bucket");

      auto newer = std::make_shared<Page>(3, std::vector<ModelRow<Ohlc>>{{{1, 1}, *bucket.value()}});
      std::weak_ptr<const Page> newer_owner = newer;

      take(ingress.publisher.publish(newer));
      newer.reset();
      take(scheduler->dispatch());
      check(latest_owner.expired(), "new aggregate replaces the one-slot pending display owner");
      take(filler.publisher.publish(std::make_shared<const int>(8)));
      refused = forwardLatest(model->publisher(), pending_latest);
      check(!refused && refused.error() == SchedulerError::WOULD_BLOCK && !newer_owner.expired(),
            "replacement also survives saturated forwarding");
      take(scheduler->dispatch());
    }

    // The producer publishes nothing more. One later caller cycle retries the retained owner.
    take(forwardLatest(model->publisher(), pending_latest));
    check(!pending_latest, "accepted forwarding clears the pending slot");
    take(scheduler->dispatch());

    const auto pin = take(model->pin());
    const auto range = take(pin.read({0, 1}));
    const auto &bar = range.rows()[0].value;

    check(pin.dataRevision() == (superseded ? 3U : 2U), "last revision arrives after saturation without republication");
    check(bar.open == 10 && bar.high == 30 && bar.low == 2 && bar.close == (superseded ? 5 : 20),
          "deferred latest snapshot preserves the complete OHLC aggregate");
    check(scheduler->metrics().data.high_water == 1, "saturation and retry stay within one scheduler slot");
  }
}

void samePinAndFrameCap() {
  constexpr SchedulerTime FRAME_INTERVAL = 100;
  constexpr SchedulerTime DURATION = 1000;

  for (const int ticks_per_ms : {1, 7}) {
    SchedulerTime now{};
    Fixture f;
    f.tree.reset();
    f.scheduler = take(Scheduler::create({}, SchedulerClock{[](void *p) noexcept {
                                                              return *static_cast<SchedulerTime *>(p);
                                                            },
                                                            &now}));
    f.tree = take(WidgetTree::create(*f.scheduler));
    f.root = take(f.tree->root());

    auto model = take(Model<Ohlc>::create(*f.tree, f.root, std::make_shared<Page>(1, std::vector<ModelRow<Ohlc>>{})));
    std::uintptr_t chart_address{}, table_address{};

    auto chart = take(f.tree->emplace<Chart<Ohlc>>(f.root, take(model->openRange()), [&](const Ohlc &v) {
      chart_address = reinterpret_cast<std::uintptr_t>(&v);

      return std::optional{v};
    }));
    std::vector<TableColumn<Ohlc>> columns;
    columns.push_back({{1, 1}, take(GraphemeText::from("Close")), 8, [&](const Ohlc &v) {
                         table_address = reinterpret_cast<std::uintptr_t>(&v);

                         return take(GraphemeText::from(std::to_string(v.close)));
                       }});

    auto table = take(f.tree->emplace<VirtualTable<Ohlc>>(f.root, take(model->openRange()), std::move(columns)));
    auto scope = take(f.scheduler->makeScope());

    std::shared_ptr<const ModelSnapshot<Ohlc>> pending_latest;
    auto ingress = take(f.scheduler->connect<ModelSnapshot<Ohlc>>(
      scope,
      [&](auto snapshot) {
        pending_latest = std::move(snapshot);
      },
      SchedulerLane::DATA, SchedulerOverflow::REPLACE_LATEST));
    OhlcBucket bucket;
    double oracle_open{}, oracle_high = -std::numeric_limits<double>::infinity(),
                          oracle_low = std::numeric_limits<double>::infinity(), oracle_close{};
    std::uint64_t revision = 1;
    std::size_t frames{};

    for (now = 1; now <= DURATION; ++now) {
      for (int tick = 0; tick < ticks_per_ms; ++tick) {
        const auto value = static_cast<double>((now * 17 + tick * 31) % 113) - 50;

        if (revision == 1) {
          oracle_open = value;
        }

        oracle_high = std::max(oracle_high, value);
        oracle_low = std::min(oracle_low, value);
        oracle_close = value;
        check(bucket.add(value), "finite replay tick accepted");
        take(ingress.publisher.publish(
          std::make_shared<Page>(++revision, std::vector<ModelRow<Ohlc>>{{{1, 1}, *bucket.value()}})));
      }
      // Frame cadence belongs to the caller; the injected clock avoids sleeps and real workers.

      if (now % FRAME_INTERVAL != 0) {
        continue;
      }

      take(f.scheduler->dispatch());
      take(forwardLatest(model->publisher(), pending_latest));
      take(f.scheduler->dispatch());

      const auto pin = take(model->pin());
      take(prepareChart(*f.tree, chart, pin, {8, 5}));
      take(prepareVirtualTable(*f.tree, table, pin, {8, 2}));
      check(chart_address == table_address && chart_address != 0, "table/chart access the exact same domain row");

      const auto rows = take(pin.read({0, 1}));
      const auto &bar = rows.rows()[0].value;
      check(bar.open == oracle_open && bar.high == oracle_high && bar.low == oracle_low && bar.close == oracle_close,
            "coalesced snapshot retains every tick's OHLC contribution");
      check(pin.dataRevision() == revision, "both views prepare latest coherent revision");
      take(f.tree->frame([&] {
        const auto bounds = take(CellRect::from({}, {8, 5}));
        take(f.tree->arrange(f.root, bounds, bounds));
        take(f.tree->arrange(chart, bounds, bounds));
        take(f.tree->arrange(table, take(CellRect::from({}, {8, 2})), bounds));

        Sink chart_sink;
        Sink table_sink;
        take(f.tree->paint(chart, chart_sink));
        take(f.tree->paint(table, table_sink));

        const auto chart_frame = take(renderFullFrame({8, 5}, chart_sink.commands));
        const auto table_frame = take(renderFullFrame({8, 2}, table_sink.commands));
        std::string close_cells;
        for (int column = 0; column < 8; ++column) {
          close_cells += take(table_frame.at({column, 1})).glyph;
        }

        check(take(chart_frame.at({0, 2})).glyph == "*", "chart paints the pinned close in the shared frame");
        check(close_cells.starts_with(std::to_string(bar.close).substr(0, 8)),
              "table paints the same pinned close in the shared frame");
      }));
      ++frames;
    }

    check(frames == DURATION / FRAME_INTERVAL, "higher update rate preserves exact caller frame cap");

    const auto metrics = f.scheduler->metrics();
    check(metrics.data.replaced > 0 && metrics.data.high_water <= 2,
          "replace-latest ingress is actually exercised and bounded");
  }
}

void prefetchedCompletionNavigation() {
  struct CachedPage : ModelSnapshot<Ohlc> {
    RowRange available;
    std::vector<ModelRow<Ohlc>> rows;

    CachedPage(std::uint64_t revision, std::uint64_t count, RowRange range)
        : ModelSnapshot(revision, count), available(range) {
      for (std::size_t i = 0; i < range.count; ++i) {
        const auto index = range.first + i;
        const auto price = static_cast<double>(index);

        rows.push_back({{index + 1, 1}, {price, price + 1, price - 1, price}});
      }
    }

    ModelRows<Ohlc> read(RowRange range) const override {
      if (range.first < available.first || range.first - available.first > available.count ||
          range.count > available.count - static_cast<std::size_t>(range.first - available.first)) {
        return {};
      }

      return {RangeState::READY,
              std::span(rows).subspan(static_cast<std::size_t>(range.first - available.first), range.count),
              {}};
    }
  };

  Fixture f;
  auto base = std::make_shared<CachedPage>(1, 1000, RowRange{});
  auto model = take(Model<Ohlc>::create(*f.tree, f.root, base, ModelOptions{9, 2, 4}));
  auto consumer = take(model->openRange());
  const auto id = consumer.id();
  std::vector<double> observed;
  auto chart = take(f.tree->emplace<Chart<Ohlc>>(f.root, std::move(consumer), [&](const Ohlc &value) {
    observed.push_back(value.close);

    return std::optional{value};
  }));
  auto work = take(prepareChart(*f.tree, chart, take(model->pin()), {3, 4}, 100));
  auto cached = std::make_shared<CachedPage>(1, 1000, RowRange{80, 60});
  const std::weak_ptr<CachedPage> lifetime = cached;

  take(work->complete(cached));
  take(f.scheduler->dispatch());
  work.reset();
  cached.reset();
  take(prepareChart(*f.tree, chart, take(model->pin()), {3, 4}, 100));

  for (std::uint64_t first = 101; first <= 120; ++first) {
    check(!take(prepareChart(*f.tree, chart, take(model->pin()), {3, 4}, first)),
          "chart forward navigation reuses its immutable completion");
  }

  for (std::uint64_t first = 120; first >= 90; --first) {
    observed.clear();
    check(!take(prepareChart(*f.tree, chart, take(model->pin()), {3, 4}, first)),
          "chart backward navigation avoids replacement work");
    check(observed.size() == 3 && observed.front() == static_cast<double>(first),
          "chart cache samples match the current consecutive logical rows");
  }

  {
    const auto pin = take(model->pin());

    check(take(pin.range(id)).range() == RowRange{100, 3}, "chart consumer result remains exact");
    check(take(pin.read({90, 3})).state() == RangeState::PENDING, "chart reuse does not change public base reads");
  }

  auto oversized = prepareChart(*f.tree, chart, take(model->pin()), {10, 4}, 90);

  check(!oversized && oversized.error() == TreeError::INVALID_ARGUMENT, "chart cache obeys the model row budget");

  auto miss = take(prepareChart(*f.tree, chart, take(model->pin()), {3, 4}, 200));

  check(miss.has_value(), "chart cache miss requests its exact new interval");
  take(f.tree->read(chart, [](const auto &value) {
    check(value.rangeState() == RangeState::PENDING, "chart does not display old samples at a new ordinal");
  }));
  take(miss->complete(std::make_shared<CachedPage>(1, 1000, RowRange{190, 60})));
  take(f.scheduler->dispatch());
  check(!take(prepareChart(*f.tree, chart, take(model->pin()), {3, 4}, 90)) && miss->stopRequested(),
        "chart reverse after completion uses its ready retained page");
  miss.reset();
  take(model->publisher().publish(std::make_shared<CachedPage>(2, 1001, RowRange{})));
  take(f.scheduler->dispatch());

  auto revised = take(prepareChart(*f.tree, chart, take(model->pin()), {3, 4}, 90));

  check(revised && revised->dataRevision() == 2 && lifetime.expired(),
        "chart releases old completion storage and requests its new domain revision");
  take(f.tree->read(chart, [](const auto &value) {
    check(value.rangeState() == RangeState::PENDING && value.dataRevision() == 2,
          "chart never displays samples from a stale domain revision");
  }));
  check(!take(prepareChart(*f.tree, chart, take(model->pin()), {0, 0}, 90)),
        "zero chart viewport cancels loading without reading rows");
}

void pendingAndReentry() {
  Fixture f;

  auto pending = std::make_shared<Page>(1, std::vector<ModelRow<Ohlc>>{}, 2);
  auto model = take(Model<Ohlc>::create(*f.tree, f.root, pending));

  auto chart = take(f.tree->emplace<Chart<Ohlc>>(f.root, take(model->openRange()), [](const Ohlc &v) {
    return std::optional{v};
  }));

  auto work = take(prepareChart(*f.tree, chart, take(model->pin()), {2, 4}));
  check(work.has_value(), "pending range returns caller-dispatched work");
  check(!take(prepareChart(*f.tree, chart, take(model->pin()), {2, 4})), "pending request returned only once");
  take(work->complete(
    std::make_shared<Page>(1, std::vector<ModelRow<Ohlc>>{{{1, 1}, {1, 1, 1, 1}}, {{2, 1}, {2, 2, 2, 2}}})));
  take(f.scheduler->dispatch());
  take(prepareChart(*f.tree, chart, take(model->pin()), {2, 4}));
  take(f.tree->read(chart, [](const auto &view) {
    check(view.rangeState() == RangeState::READY, "completion readiness reaches chart");
  }));
  check(pending->reads == 4, "completed consumer avoids new base read");
  take(model->publisher().publish(std::make_shared<Page>(2, std::vector<ModelRow<Ohlc>>{{{1, 1}, {3, 3, 3, 3}}})));
  take(f.scheduler->dispatch());
  Node<Chart<Ohlc>> reentrant;
  reentrant = take(f.tree->emplace<Chart<Ohlc>>(f.root, take(model->openRange()), [&](const Ohlc &v) {
    auto result = prepareChart(*f.tree, reentrant, take(model->pin()), {1, 3});
    check(!result && result.error() == TreeError::WOULD_BLOCK, "recursive prepare rejects without corrupting staging");

    return std::optional{v};
  }));
  take(prepareChart(*f.tree, reentrant, take(model->pin()), {1, 3}));
}

} // namespace

namespace {
void allocationFailuresPreservePresentation(bool fine = false, bool projections = false) {
  constexpr std::ptrdiff_t MAX_ALLOCATION_BUDGET = 256;
  bool completed{};
  std::ptrdiff_t rejected{};

  for (std::ptrdiff_t budget = 0; budget < MAX_ALLOCATION_BUDGET; ++budget) {
    Fixture f;
    auto initial =
      std::make_shared<Page>(1, std::vector<ModelRow<Ohlc>>{{{1, 1}, {2, 2, 2, 2}}, {{2, 1}, {4, 4, 4, 4}}});
    auto model = take(Model<Ohlc>::create(*f.tree, f.root, initial));
    ChartOptions options;

    if (fine) {
      options.resolution = ChartResolution::SUBCELL;
      options.glyph_set = ChartGlyphSet::BOX_DRAWING;
    }

    options.line = ink();
    options.y_range = ChartRange{0, 10};

    std::vector<ChartTrace<Ohlc>> traces(0);
    std::function<CellStyle(const Ohlc &)> color;

    if (projections) {
      traces.push_back({[](const Ohlc &v) {
                          return std::optional{v.close + 0.5};
                        },
                        ink()});
      color = [](const Ohlc &) {
        return ink();
      };
      ChartBrushes brushes;

      brushes.line = "e";

      for (int accent = 0; accent < 16; ++accent) {
        brushes.line += "\xcc\x81";
      }

      options.brushes = std::make_shared<const ChartBrushes>(std::move(brushes));
    }

    auto chart = take(f.tree->emplace<Chart<Ohlc>>(
      f.root, take(model->openRange()),
      [](const Ohlc &bar) {
        return std::optional{bar};
      },
      options, DEFAULT_VIEWPORT_POLICY, std::move(traces), std::move(color)));

    take(prepareChart(*f.tree, chart, take(model->pin()), {2, 5}));

    const auto before = pixels(draw(f, chart, {2, 5}));
    auto replacement =
      std::make_shared<Page>(2, std::vector<ModelRow<Ohlc>>{{{1, 1}, {7, 7, 7, 7}}, {{2, 1}, {9, 9, 9, 9}}});

    take(model->publisher().publish(replacement));
    take(f.scheduler->dispatch());

    const auto pin = take(model->pin());

    take(f.tree->consumeFrameRequest());
    allocation_test::budget = static_cast<std::size_t>(budget);
    allocation_test::scenario = projections ? "fine-projections" : fine ? "fine" : "cell";

    // Only preparation is fault-injected. Verification and teardown run with allocation restored.
    allocation_test::remaining = budget;

    auto result = prepareChart(*f.tree, chart, pin, {1, 3}, 1);

    allocation_test::remaining = -1;

    if (result) {
      completed = true;
      check(take(f.tree->consumeFrameRequest()) == Invalidation::PAINT, "successful prepare invalidates paint");
      take(f.tree->read(chart, [](const auto &view) {
        check(view.dataRevision() == 2 && view.visibleRange() == RowRange{1, 1},
              "successful staging commits replacement revision and interval together");
      }));

      break;
    }

    ++rejected;
    check(result.error() == TreeError::NO_MEMORY, "every rejected allocation is observable as NO_MEMORY");
    check(take(f.tree->consumeFrameRequest()) == Invalidation::NONE, "failed staging preserves invalidation");
    take(f.tree->read(chart, [](const auto &view) {
      check(view.dataRevision() == 1 && view.visibleRange() == RowRange{0, 2} && view.rangeState() == RangeState::READY,
            "failed staging preserves prior frame revision, range and readiness");
    }));
    check(pixels(draw(f, chart, {2, 5})) == before, "failed staging preserves old viewport and exact cells");
  }

  check(completed && rejected > 0, "allocation sweep reaches a successful preparation after exercising failures");
}
} // namespace

namespace {
CellBuffer drawSurface(Fixture &f, Node<ChartSurface> node, CellSize size, WidthPolicy policy = {}) {
  std::optional<CellBuffer> result;

  take(f.tree->frame([&] {
    const auto bounds = take(CellRect::from({}, size));

    take(f.tree->arrange(f.root, bounds, bounds));
    take(f.tree->arrange(node, bounds, bounds));

    Sink sink;

    take(f.tree->paint(node, sink));
    result.emplace(take(renderFullFrame(size, sink.commands, policy)));
  }));

  return std::move(*result);
}

bool sameSurface(const CellBuffer &left, const CellBuffer &right) {
  if (left.size() != right.size()) {
    return false;
  }

  for (int y = 0; y < left.size().height; ++y) {
    for (int x = 0; x < left.size().width; ++x) {
      const auto a = take(left.at({x, y}));
      const auto b = take(right.at({x, y}));

      if (a.glyph != b.glyph || a.style != b.style) {
        return false;
      }
    }
  }

  return true;
}

void themedChartSurfaceRecipes() {
  static_assert(requires { ui::chartSurface({}); });

  auto app = take(Application::create());
  auto scene = take(ManagedScene::create(*app));
  ui::Ref<ChartSurface> reference;

  const auto surface = take(ui::mount(*scene, ui::chartSurface(reference)));
  const CellSize size{8, 5};

  check(reference.node() == surface, "themed chart recipe publishes its original typed observation");
  take(prepareProgressRing(app->tree(), surface, .5, size));

  for (const auto light : {false, true}) {
    take(scene->theme(light ? catppuccinLatteTheme() : nordTheme()));
    take(scene->prepare(*app, size));

    const auto background = light ? RgbColor{0xEF, 0xF1, 0xF5} : RgbColor{0x2E, 0x34, 0x40};
    const auto foreground = light ? RgbColor{0x4C, 0x4F, 0x69} : RgbColor{0xD8, 0xDE, 0xE9};

    take(app->tree().frame([&] {
      const auto bounds = take(CellRect::from({}, size));

      take(layoutTree(app->tree(), take(app->tree().root()), bounds, bounds));

      Sink sink;

      take(app->tree().paint(surface, sink));

      const auto rendered = take(renderFullFrame(size, sink.commands));

      for (int y = 0; y < size.height; ++y) {
        for (int x = 0; x < size.width; ++x) {
          check(take(rendered.at({x, y})).style.background == background,
                "themed chart recipe fills every cell from the active theme without restaging data");
        }
      }

      check(take(rendered.at({2, 2})).style.foreground == foreground,
            "ring percentage inherits the active theme foreground without restaging data");
    }));
  }
}

void valueSurfaceRangeAndLabels() {
  Fixture f;
  ChartSurfaceOptions fixed;

  fixed.range = ChartRange{0, 2};
  fixed.heatLow = {0, 0, 0};
  fixed.heatHigh = {200, 200, 200};

  const auto heat = take(f.tree->emplace<ChartSurface>(f.root, fixed));
  const std::array<double, 3> values{-1, 1, 3};

  take(prepareHeatMap(*f.tree, heat, {values, 1, 3}, {3, 1}));

  const auto frame = drawSurface(f, heat, {3, 1});

  check(take(frame.at({0, 0})).style.foreground == fixed.heatLow &&
          take(frame.at({1, 0})).style.foreground == RgbColor{100, 100, 100} &&
          take(frame.at({2, 0})).style.foreground == fixed.heatHigh,
        "fixed heat scale clips finite values at both endpoints");

  ChartSurfaceOptions wide;

  wide.widthPolicy.ambiguous = AmbiguousWidth::WIDE;
  wide.glyphSet = ChartGlyphSet::BOX_DRAWING;

  const auto bars = take(f.tree->emplace<ChartSurface>(f.root, wide));
  const std::array<ChartBar, 1> names{{{"界界界 cafe\u0301", 1}}};

  take(prepareHorizontalBars(*f.tree, bars, names, {12, 1}));

  const auto labels = drawSurface(f, bars, {12, 1}, wide.widthPolicy);

  check(take(labels.at({0, 0})).glyph == "界" && take(labels.at({2, 0})).glyph == "界" &&
          take(labels.at({4, 0})).glyph == " ",
        "bar labels never cut a wide grapheme into the plot column");
  check(take(labels.at({6, 0})).glyph == "#", "wide Unicode policy selects the complete existing ASCII chart brush");

  const std::array<ChartBar, 2> gaps{
    {{"nan", std::numeric_limits<double>::quiet_NaN()}, {"infinite", std::numeric_limits<double>::infinity()}}};

  take(prepareHorizontalBars(*f.tree, bars, gaps, {24, 2}));

  const auto missing = drawSurface(f, bars, {24, 2}, wide.widthPolicy);

  check(take(missing.at({18, 0})).glyph == "n" && take(missing.at({18, 1})).glyph == "n",
        "nonfinite horizontal values retain labels and explicit n/a numeric fields");

  const std::array<ChartBar, 1> control{{{"\x1b[31m", 1}}};

  check(prepareHorizontalBars(*f.tree, bars, control, {12, 1}) == std::unexpected(TreeError::INVALID_ARGUMENT),
        "terminal controls in a visible label are rejected before publication");
}

void boundedHeatSurfaces() {
  Fixture f;
  ChartSurfaceOptions options;

  options.heatLow = {0, 0, 0};
  options.heatHigh = {200, 200, 200};
  options.maxPreparedCells = 16;

  const auto surface = take(f.tree->emplace<ChartSurface>(f.root, options));
  std::vector<double> values(1000000, 1e300);

  values[0] = 0;
  values[1] = 1;
  values[1000] = std::numeric_limits<double>::quiet_NaN();
  values[1001] = 2;

  take(prepareHeatMap(*f.tree, surface, {values, 1000, 1000}, {2, 2}));

  const auto initial = drawSurface(f, surface, {2, 2});

  check(take(initial.at({0, 0})).style.foreground == RgbColor{0, 0, 0} &&
          take(initial.at({1, 0})).style.foreground == RgbColor{100, 100, 100} &&
          take(initial.at({1, 1})).style.foreground == RgbColor{200, 200, 200},
        "heat scale reads only the visible finite cells of a million-value source");
  check(take(initial.at({0, 1})).glyph == " ", "nonfinite heat cells are gaps");

  values[0] = 2;
  check(sameSurface(initial, drawSurface(f, surface, {2, 2})), "heat paint never rereads the borrowed matrix");
  check(prepareHeatMap(*f.tree, surface, {values, 1000, 1000}, {5, 5}) == std::unexpected(TreeError::WOULD_BLOCK),
        "viewport area budget rejects before replacing old heat presentation");
  check(sameSurface(initial, drawSurface(f, surface, {2, 2})), "over-budget heat staging preserves old cells");

  const std::array<double, 2> extremes{-std::numeric_limits<double>::max(), std::numeric_limits<double>::max()};

  take(prepareHeatMap(*f.tree, surface, {extremes, 1, 2}, {2, 1}));

  const auto extremeFrame = drawSurface(f, surface, {2, 1});

  check(take(extremeFrame.at({0, 0})).style.foreground == options.heatLow &&
          take(extremeFrame.at({1, 0})).style.foreground == options.heatHigh,
        "finite opposite extreme bounds do not overflow the heat scale");
  check(prepareHeatMap(*f.tree, surface, {extremes, 2, 2}, {2, 1}) == std::unexpected(TreeError::INVALID_ARGUMENT),
        "insufficient matrix storage is rejected");
  check(prepareHeatMap(*f.tree, surface,
                       {extremes, std::numeric_limits<std::size_t>::max(), 2, std::numeric_limits<std::size_t>::max()},
                       {2, 1}) == std::unexpected(TreeError::INVALID_ARGUMENT),
        "matrix extent and stride validation does not overflow");

  take(prepareHeatMap(*f.tree, surface, {values, 1000, 1000}, {0, std::numeric_limits<std::int32_t>::max()}));
  take(prepareHorizontalBars(*f.tree, surface, {}, {0, std::numeric_limits<std::int32_t>::max()}));
  take(prepareProgressRing(*f.tree, surface, .5, {0, std::numeric_limits<std::int32_t>::max()}));
  check(prepareProgressRing(*f.tree, surface, .5, {-1, 2}) == std::unexpected(TreeError::INVALID_ARGUMENT),
        "negative extents are typed errors");
}

void labeledBarsAndProgressRings() {
  Fixture f;
  ChartSurfaceOptions options;

  options.positive.foreground = RgbColor{1, 2, 3};
  options.negative.foreground = RgbColor{4, 5, 6};

  const auto surface = take(f.tree->emplace<ChartSurface>(f.root, options));
  std::string firstLabel = "A long visible caption";
  const std::array<ChartBar, 4> bars{
    {{firstLabel, -2}, {"positive", 2}, {"zero", 0}, {"hidden", std::numeric_limits<double>::max()}}};

  take(prepareHorizontalBars(*f.tree, surface, bars, {24, 3}));

  const auto frame = drawSurface(f, surface, {24, 3});
  bool positive{}, negative{};

  for (int x = 0; x < frame.size().width; ++x) {
    positive = positive || take(frame.at({x, 1})).style.foreground == options.positive.foreground;
    negative = negative || take(frame.at({x, 0})).style.foreground == options.negative.foreground;
  }

  check(positive && negative, "horizontal signed bars retain both directions with hidden extremes excluded");
  check(take(frame.at({0, 0})).glyph == "A" && take(frame.at({23, 1})).glyph == " ",
        "bounded labels and numeric fields remain in their reserved columns");

  firstLabel.assign(firstLabel.size(), 'X');
  check(sameSurface(frame, drawSurface(f, surface, {24, 3})), "bar labels are owned after preparation");

  for (const auto fraction : {0.0, .25, .75, .999, 1.0}) {
    take(prepareProgressRing(*f.tree, surface, fraction, {15, 7}));

    const auto ring = drawSurface(f, surface, {15, 7});
    bool active{};

    for (int y = 0; y < ring.size().height; ++y) {
      for (int x = 0; x < ring.size().width; ++x) {
        active = active || take(ring.at({x, y})).style.foreground == options.positive.foreground;
      }
    }

    check(active == (fraction > 0), "ring completion colors the clockwise arc including exact endpoints");
  }

  check(prepareProgressRing(*f.tree, surface, std::numeric_limits<double>::infinity(), {15, 7}) ==
          std::unexpected(TreeError::INVALID_ARGUMENT),
        "nonfinite ring values are rejected");
  check(prepareProgressRing(*f.tree, surface, -1, {15, 7}) == std::unexpected(TreeError::INVALID_ARGUMENT),
        "negative ring values are rejected");

  for (const auto size : {CellSize{1, 1}, CellSize{2, 1}, CellSize{2, 2}, CellSize{3, 3}}) {
    take(prepareProgressRing(*f.tree, surface, .5, size));
    static_cast<void>(drawSurface(f, surface, size));
  }

  const auto bounds = take(CellRect::from({}, {4, 3}));

  take(f.tree->arrange(f.root, bounds, bounds));
  take(f.tree->arrange(surface, bounds, bounds));

  Sink stale;
  std::expected<void, TreeError> painted;

  take(f.tree->frame([&] {
    painted = f.tree->paint(surface, stale);
  }));
  check(painted == std::unexpected(TreeError::INVALID_GEOMETRY) && stale.commands.empty(),
        "surface paint rejects stale size before submitting commands");

  ChartSurfaceOptions budget;

  budget.maxLabelBytes = 4;

  const auto limited = take(f.tree->emplace<ChartSurface>(f.root, budget));
  const std::array<ChartBar, 1> oversized{{{"a visible label beyond budget", 1}}};

  check(prepareHorizontalBars(*f.tree, limited, oversized, {12, 1}) == std::unexpected(TreeError::WOULD_BLOCK),
        "visible label-byte budget rejects before copying an oversized label");
}

void numericSurfaceLabels() {
  Fixture f;
  ChartSurfaceOptions options;

  options.maxLabelCells = 0;

  const auto surface = take(f.tree->emplace<ChartSurface>(f.root, options));
  const std::array<ChartBar, 8> values{{{"", 1.234567},
                                        {"", -0.0},
                                        {"", 1e20},
                                        {"", 1e-20},
                                        {"", std::numeric_limits<double>::max()},
                                        {"", std::numeric_limits<double>::quiet_NaN()},
                                        {"", .0001234},
                                        {"", 999.9}}};
  const std::array<std::string_view, 8> expected{"1.23",     "-0",  "1e+20",    "1e-20",
                                                 "1.8e+308", "n/a", "0.000123", "1e+03"};

  take(prepareHorizontalBars(*f.tree, surface, values, {48, 8}));

  const auto numbers = drawSurface(f, surface, {48, 8});

  for (std::size_t row = 0; row < expected.size(); ++row) {
    for (std::size_t cell = 0; cell < expected[row].size(); ++cell) {
      check(take(numbers.at({36 + static_cast<std::int32_t>(cell), static_cast<std::int32_t>(row)})).glyph ==
              expected[row].substr(cell, 1),
            "bar numbers retain three significant digits, exponent spelling and signed zero after staging");
    }
  }

  struct Percentage {
    double fraction;
    std::string_view label;
    std::int32_t left;
  };

  for (const auto value :
       {Percentage{0, "0%", 2}, Percentage{.5, "50%", 2}, Percentage{.999, "99%", 2}, Percentage{1, "100%", 1}}) {
    take(prepareProgressRing(*f.tree, surface, value.fraction, {7, 5}));

    const auto rendered = drawSurface(f, surface, {7, 5});

    for (std::size_t cell = 0; cell < value.label.size(); ++cell) {
      check(take(rendered.at({value.left + static_cast<std::int32_t>(cell), 2})).glyph == value.label.substr(cell, 1),
            "ring percentages retain their owned text and centered placement");
    }
  }
}

void surfaceAllocationFailures() {
  Fixture f;
  const auto surface = take(f.tree->emplace<ChartSurface>(f.root));
  const CellSize viewport{12, 5};
  const std::array<double, 2> heat{1, 2};
  const std::array<double, 2> replacementHeat{7, 3};
  const std::array<ChartBar, 2> bars{{{"negative", -2}, {"positive", 3}}};

  take(prepareHeatMap(*f.tree, surface, {heat, 1, 2}, viewport));

  const auto sweep = [&](const char *scenario, auto prepare) {
    const auto baseline = drawSurface(f, surface, viewport);
    bool completed{};

    for (std::ptrdiff_t budget = 0; budget < 512 && !completed; ++budget) {
      allocation_test::scenario = scenario;
      allocation_test::budget = static_cast<std::size_t>(budget);
      allocation_test::remaining = budget;

      const auto result = prepare();

      allocation_test::remaining = -1;

      if (result) {
        completed = true;
      } else {
        check(result.error() == TreeError::NO_MEMORY, "surface allocation failure retains the precise cause");
        check(sameSurface(baseline, drawSurface(f, surface, viewport)),
              "failed surface staging preserves the prior presentation");
      }
    }

    check(completed, "each surface allocation sweep reaches successful preparation without raising its budget");
  };

  sweep("value-surface-heat", [&] {
    return prepareHeatMap(*f.tree, surface, {replacementHeat, 1, 2}, viewport);
  });
  sweep("value-surface-bars", [&] {
    return prepareHorizontalBars(*f.tree, surface, bars, viewport);
  });
  sweep("value-surface-ring", [&] {
    return prepareProgressRing(*f.tree, surface, .75, viewport);
  });

  struct NoAllocationSink final : PaintContext {
    std::size_t commands{};

    std::expected<void, TreeError> submit(std::span<const RenderCommand> values) override {
      commands += values.size();
      return {};
    }
  } sink;

  std::expected<void, TreeError> painted;

  take(f.tree->frame([&] {
    allocation_test::scenario = "value-surface-paint";
    allocation_test::budget = 0;
    allocation_test::remaining = 0;
    painted = f.tree->paint(surface, sink);
    allocation_test::remaining = -1;
  }));
  check(painted.has_value() && sink.commands != 0, "surface paint does not allocate owning storage");
}

void surfaceReentryAndRemoval() {
  Fixture f;
  const auto surface = take(f.tree->emplace<ChartSurface>(f.root));

  struct Context {
    WidgetTree *tree;
    Node<ChartSurface> surface;
    std::expected<void, TreeError> nested;
  } context{f.tree.get(), surface, {}};

  allocation_test::hookContext = &context;
  allocation_test::hook = [](void *value) {
    auto &entered = *static_cast<Context *>(value);
    entered.nested = prepareProgressRing(*entered.tree, entered.surface, .5, {7, 5});
  };

  take(prepareProgressRing(*f.tree, surface, .25, {7, 5}));
  check(context.nested == std::unexpected(TreeError::WOULD_BLOCK), "same-surface reentrant staging is rejected");

  allocation_test::hook = [](void *value) {
    auto &entered = *static_cast<Context *>(value);
    entered.nested = entered.tree->remove(entered.surface);
  };

  const auto removed = prepareProgressRing(*f.tree, surface, .75, {7, 5});

  check(context.nested.has_value() && removed == std::unexpected(TreeError::STALE_NODE),
        "nested removal retains widget storage through staging and returns stale identity");
  allocation_test::hookContext = nullptr;
}
} // namespace

int main() {
  std::set_terminate(allocation_test::terminateDiagnostic);

  barAndOhlcGeometry();
  columnBoundsAndScale();
  ohlcTicksClipIndependently();
  preparedBrushOwnership();
  projectedLayersStageTogether();
  prefetchedCompletionNavigation();
  allocationFailuresPreservePresentation();
  allocationFailuresPreservePresentation(true);
  allocationFailuresPreservePresentation(true, true);
  retainedLatestSurvivesSaturation();
  themedChartSurfaceRecipes();
  valueSurfaceRangeAndLabels();
  boundedHeatSurfaces();
  labeledBarsAndProgressRings();
  numericSurfaceLabels();
  surfaceAllocationFailures();
  surfaceReentryAndRemoval();
  canvasOracle();
  bucket();
  charts();
  themedChartBackground();
  themedChartBackground(true);
  readableCandleGlyphs();
  candleSpacingBounds();
  edgeCasesAndOwnership();
  samePinAndFrameCap();
  pendingAndReentry();

  return failures ? 1 : 0;
}
