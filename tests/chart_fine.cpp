// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <array>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <portals/chart.hpp>

namespace {
using namespace portals;
int failures{};

void check(bool value, const char *message) {
  if (!value) {
    std::cerr << message << '\n';
    ++failures;
  }
}

template <class T, class E> T take(std::expected<T, E> result) {
  if (!result) {
    std::cerr << "fixture failure\n";
    std::abort();
  }

  if constexpr (!std::is_void_v<T>) {
    return std::move(*result);
  }
}

struct Sink final : PaintContext {
  std::vector<RenderCommand> commands;
  std::size_t calls{};
  std::size_t rejectAt{std::numeric_limits<std::size_t>::max()};

  std::expected<void, TreeError> submit(std::span<const RenderCommand> values) override {
    if (calls++ == rejectAt) {
      return std::unexpected(TreeError::WOULD_BLOCK);
    }

    for (const auto &value : values) {
      commands.push_back(value);
    }

    return {};
  }
};

ChartOptions fineOptions(ChartMode mode = ChartMode::CANDLES) {
  ChartOptions options;

  options.mode = mode;
  options.glyph_set = ChartGlyphSet::BOX_DRAWING;
  options.resolution = ChartResolution::SUBCELL;
  options.y_range = ChartRange{0, 3};

  return options;
}

detail::ChartPlot prepare(CellSize size, ChartOptions options, std::span<const std::optional<Ohlc>> samples,
                          std::span<const detail::ChartTraceValues> traces = {},
                          std::span<const CellStyle> styles = {}) {
  auto glyphs = take(detail::chartGlyphs(options.width_policy, options.glyph_set, options.brushes.get()));

  return take(detail::prepareChartPlot(size, options, samples, glyphs, traces, styles));
}

CellBuffer draw(const detail::ChartPlot &plot, CellSize size, CellStyle background = {}, WidthPolicy policy = {}) {
  Sink sink;

  take(detail::paintChartPlot(sink, size, background, plot));

  return take(renderFullFrame(size, sink.commands, policy));
}

std::string_view glyph(const CellBuffer &buffer, int x, int y) {
  return take(buffer.at({x, y})).glyph;
}

Ohlc point(double value) {
  return {value, value, value, value};
}

void halfRowBodiesAndWicks() {
  const auto options = fineOptions();
  const std::array<std::optional<Ohlc>, 4> samples{Ohlc{3, 3, 2, 2}, Ohlc{2, 2, 1, 1}, Ohlc{1, 1, 0, 0},
                                                   Ohlc{2, 2, 2, 2}};
  const auto frame = draw(prepare({4, 2}, options, samples), {4, 2});

  check(glyph(frame, 0, 0) == "█" && glyph(frame, 0, 1) == " ", "upper pair of half rows forms a full body");
  check(glyph(frame, 1, 0) == "▄" && glyph(frame, 1, 1) == "▀", "body crossing a row boundary keeps both halves");
  check(glyph(frame, 2, 0) == " " && glyph(frame, 2, 1) == "█", "lower pair of half rows forms a full body");
  check(glyph(frame, 3, 0) == "▄", "equal prices retain a visible half-row body");

  auto wickOptions = options;

  wickOptions.y_range = ChartRange{0, 7};

  const std::array<std::optional<Ohlc>, 1> wick{Ohlc{3, 7, 0, 4}};
  const auto wickFrame = draw(prepare({1, 4}, wickOptions, wick), {1, 4});

  check(glyph(wickFrame, 0, 0) == "│" && glyph(wickFrame, 0, 3) == "│", "uncovered wick uses a thin stem");
  check(glyph(wickFrame, 0, 1) == "▄" && glyph(wickFrame, 0, 2) == "▀", "body takes precedence over its wick");

  const std::array<std::optional<Ohlc>, 2> halfWick{Ohlc{3, 4, 2, 3}, Ohlc{4, 5, 3, 4}};
  const auto halfWickFrame = draw(prepare({2, 4}, wickOptions, halfWick), {2, 4});

  check(glyph(halfWickFrame, 0, 2) == "▀", "short body keeps its quantized upper half");
  check(glyph(halfWickFrame, 0, 1) == "╷" && glyph(halfWickFrame, 1, 2) == "╵",
        "wick endpoints preserve lower and upper half-row strokes");
}

void gapsClippingAndBoundedColumns() {
  auto options = fineOptions();

  options.candle_gap = 1;
  options.y_range = ChartRange{0, 7};

  const std::array<std::optional<Ohlc>, 4> samples{Ohlc{20, 21, 19, 20}, std::nullopt, Ohlc{3, 7, 0, 4},
                                                   Ohlc{2, 1, 0, 2}};
  const auto frame = draw(prepare({7, 4}, options, samples), {7, 4});

  check(glyph(frame, 0, 0) == " " && glyph(frame, 0, 3) == " ", "wholly offscale candle does not invent edge marks");
  check(glyph(frame, 1, 2) == " " && glyph(frame, 2, 2) == " " && glyph(frame, 3, 2) == " ",
        "configured gap and absent bucket stay empty");
  check(glyph(frame, 4, 0) == "│" && glyph(frame, 6, 2) == " ",
        "finite visible bucket draws and invalid OHLC is a gap");

  options.column_width = std::numeric_limits<std::int32_t>::max();
  options.candle_gap = std::numeric_limits<std::int32_t>::max();

  const std::array<std::optional<Ohlc>, 2> huge{Ohlc{0, 7, 0, 7}, Ohlc{0, 7, 0, 7}};
  const auto plot = prepare({2, 2}, options, huge);

  check(plot.cells.size() == 4, "huge column width is clipped before iteration and secondary samples are ignored");

  options = fineOptions();

  const std::array<std::optional<Ohlc>, 1> crossing{Ohlc{-1, 4, -1, 4}};
  const auto crossingFrame = draw(prepare({1, 2}, options, crossing), {1, 2});

  check(glyph(crossingFrame, 0, 0) == "█" && glyph(crossingFrame, 0, 1) == "█",
        "body crossing both scale endpoints is clipped in logical space");
}

void braillePrecisionAndLineClipping() {
  const auto options = fineOptions(ChartMode::LINE);
  constexpr std::array<std::string_view, 4> EXPECTED{"⠁", "⠂", "⠄", "⡀"};

  for (std::size_t index = 0; index < EXPECTED.size(); ++index) {
    const std::array<std::optional<Ohlc>, 1> samples{point(3 - static_cast<double>(index))};
    const auto frame = draw(prepare({1, 1}, options, samples), {1, 1});

    check(glyph(frame, 0, 0) == EXPECTED[index], "each fractional line row selects a distinct standard Braille dot");
  }

  auto spaced = options;

  spaced.column_width = 4;

  const std::array<std::optional<Ohlc>, 2> samples{point(-3), point(6)};
  const auto crossing = draw(prepare({5, 2}, spaced, samples), {5, 2});

  check(glyph(crossing, 0, 1) == " " && glyph(crossing, 4, 0) == " ",
        "offscale line endpoints are not clamped into false points");
  check(glyph(crossing, 2, 0) != " " || glyph(crossing, 2, 1) != " ",
        "offscale endpoints preserve the visible crossing");

  const auto huge = std::numeric_limits<double>::max();
  const std::array<std::optional<Ohlc>, 2> extreme{point(-huge), point(huge)};
  const auto extremeFrame = draw(prepare({5, 2}, spaced, extreme), {5, 2});

  check(glyph(extremeFrame, 2, 0) != " " || glyph(extremeFrame, 2, 1) != " ",
        "opposing extreme doubles clip without integer overflow");
}

void tracePriorityGapsAndScale() {
  auto options = fineOptions();

  options.column_width = 3;

  const std::array<std::optional<Ohlc>, 1> sample{Ohlc{1, 3, 0, 2}};
  const CellStyle traceStyle{RgbColor{220, 190, 50}, {}, true};
  const std::array<detail::ChartTraceValues, 1> traces{{{traceStyle, {2.}}}};
  const auto frame = draw(prepare({3, 2}, options, sample, traces), {3, 2});

  check(glyph(frame, 1, 0) == "▄", "trace crossing the candle body preserves the body glyph");
  check(take(frame.at({1, 0})).style.foreground == options.rising.foreground, "body priority also preserves its style");

  const std::array<detail::ChartTraceValues, 1> wickTrace{{{traceStyle, {3.}}}};
  const auto wickFrame = draw(prepare({3, 2}, options, sample, wickTrace), {3, 2});

  // This upper row also contains a body half; preserve the complete body cell.
  check(glyph(wickFrame, 1, 0) == "▄", "priority applies to the complete terminal body cell");

  auto tallOptions = options;

  tallOptions.y_range = ChartRange{0, 7};

  const std::array<std::optional<Ohlc>, 1> tall{Ohlc{3, 7, 0, 4}};
  const std::array<detail::ChartTraceValues, 1> overWick{{{traceStyle, {7.}}}};
  const auto overWickFrame = draw(prepare({3, 4}, tallOptions, tall, overWick), {3, 4});

  check(glyph(overWickFrame, 1, 0) == "⠁" && take(overWickFrame.at({1, 0})).style.foreground == traceStyle.foreground,
        "wick yields to the trace at the unshifted candle bucket center");

  options.column_width = 1;
  options.candle_gap = 1;

  const std::array<std::optional<Ohlc>, 3> missing{std::nullopt, std::nullopt, std::nullopt};
  const std::array<detail::ChartTraceValues, 1> broken{{{traceStyle, {2., std::nullopt, 2.}}}};
  const auto gaps = draw(prepare({5, 2}, options, missing, broken), {5, 2});

  check(glyph(gaps, 0, 0) != " " && glyph(gaps, 4, 0) != " " && glyph(gaps, 1, 0) == " " && glyph(gaps, 2, 0) == " " &&
          glyph(gaps, 3, 0) == " ",
        "trace nullopt breaks only its own line and preserves bucket alignment");

  const std::array<detail::ChartTraceValues, 1> continuous{{{traceStyle, {2., 2., 2.}}}};
  const auto independent = draw(prepare({5, 2}, options, missing, continuous), {5, 2});

  check(glyph(independent, 1, 0) != " " && glyph(independent, 3, 0) != " ",
        "primary gaps do not disconnect a finite trace");

  const std::array<detail::ChartTraceValues, 1> nonfinite{
    {{traceStyle, {2., std::numeric_limits<double>::infinity(), 2.}}}};
  const auto finiteGaps = draw(prepare({5, 2}, options, missing, nonfinite), {5, 2});

  check(glyph(finiteGaps, 2, 0) == " " && glyph(finiteGaps, 3, 0) == " ",
        "nonfinite trace values break the connection");

  options = fineOptions(ChartMode::LINE);
  options.y_range.reset();

  const std::array<std::optional<Ohlc>, 1> low{point(0)};
  const std::array<detail::ChartTraceValues, 1> high{{{traceStyle, {10.}}}};
  const auto autoScale = draw(prepare({1, 3}, options, low, high), {1, 3});

  check(glyph(autoScale, 0, 0) != " " && glyph(autoScale, 0, 2) != " ",
        "automatic scale includes finite overlay values");

  const CellStyle lastStyle{RgbColor{210, 80, 170}};
  const std::array<detail::ChartTraceValues, 2> overlap{{{traceStyle, {1.}}, {lastStyle, {1.}}}};
  const auto ordered = draw(prepare({1, 1}, fineOptions(ChartMode::LINE), {}, overlap), {1, 1});

  check(take(ordered.at({0, 0})).style.foreground == lastStyle.foreground, "later traces win at intersecting cells");
}

void barStylesAndBackground() {
  auto options = fineOptions(ChartMode::BARS);

  const CellStyle first{RgbColor{255, 90, 10}};
  const CellStyle second{RgbColor{20, 180, 255}, RgbColor{7, 8, 9}, true};
  const std::array<CellStyle, 2> styles{first, second};
  const std::array<std::optional<Ohlc>, 2> samples{point(2), point(2)};
  const auto plot = prepare({2, 2}, options, samples, {}, styles);
  const CellStyle background{{}, RgbColor{11, 22, 33}};
  const auto frame = draw(plot, {2, 2}, background);

  check(glyph(frame, 0, 0) == "▄" && glyph(frame, 0, 1) == "█", "bars use half-row filling from zero");
  check(take(frame.at({0, 1})).style.foreground == first.foreground &&
          take(frame.at({1, 1})).style.foreground == second.foreground,
        "positive volume bars accept independent per-row direction colors");
  check(take(frame.at({0, 1})).style.background == background.background &&
          take(frame.at({1, 1})).style.background == second.background,
        "paint resolves inherited backgrounds and preserves explicit brush background");

  const CellStyle changed{{}, RgbColor{44, 55, 66}};
  const auto repainted = draw(plot, {2, 2}, changed);

  check(take(repainted.at({0, 1})).style.background == changed.background,
        "prepared cells inherit the current paint background");
}

void fallbackMatchesCellGeometry() {
  const std::array<std::optional<Ohlc>, 3> samples{Ohlc{1, 3, 0, 2}, std::nullopt, Ohlc{2, 4, -2, 1}};

  for (auto mode : {ChartMode::LINE, ChartMode::CANDLES, ChartMode::BARS, ChartMode::OHLC}) {
    for (int profile = 0; profile < 4; ++profile) {
      auto options = fineOptions(mode);

      options.column_width = 3;
      options.candle_gap = 1;

      if (profile == 0) {
        options.glyph_set = ChartGlyphSet::ASCII;
      } else if (profile == 1) {
        options.brushes = std::make_shared<ChartBrushes>();
      } else if (profile == 2) {
        options.width_policy.ambiguous = AmbiguousWidth::WIDE;
      } else {
        options.resolution = ChartResolution::CELL;
      }

      const auto glyphs = take(detail::chartGlyphs(options.width_policy, options.glyph_set, options.brushes.get()));
      const auto plot = prepare({12, 5}, options, samples);
      const auto actual = draw(plot, {12, 5}, {}, options.width_policy);
      Sink reference;

      take(detail::paintChart(reference, {12, 5}, options, samples, glyphs));

      const auto expected = take(renderFullFrame({12, 5}, reference.commands, options.width_policy));

      for (int y = 0; y < 5; ++y) {
        for (int x = 0; x < 12; ++x) {
          const auto a = take(actual.at({x, y}));
          const auto b = take(expected.at({x, y}));

          check(a.glyph == b.glyph && a.style == b.style, "fallback retains exact existing CELL glyphs and styles");
        }
      }
    }
  }
}

void ohlcPrimaryKeepsCellAndBrailleOverlay() {
  auto options = fineOptions(ChartMode::OHLC);

  options.column_width = 3;
  options.candle_gap = 1;

  const std::array<std::optional<Ohlc>, 2> samples{Ohlc{1, 2, 1, 2}, Ohlc{1, 2, 1, 2}};
  const CellStyle traceStyle{RgbColor{220, 190, 50}};
  const std::array<detail::ChartTraceValues, 1> traces{{{traceStyle, {3., 3.}}}};
  const auto frame = draw(prepare({7, 4}, options, samples, traces), {7, 4});
  const auto glyphs = take(detail::chartGlyphs(options.width_policy, options.glyph_set));
  Sink reference;

  take(detail::paintChart(reference, {7, 4}, options, samples, glyphs));

  const auto cellFrame = take(renderFullFrame({7, 4}, reference.commands));

  for (int y = 1; y < 4; ++y) {
    for (int x = 0; x < 7; ++x) {
      const auto actual = take(frame.at({x, y}));
      const auto expected = take(cellFrame.at({x, y}));

      check(actual.glyph == expected.glyph && actual.style == expected.style,
            "OHLC primary preserves exact CELL stems, open ticks and close ticks beneath the overlay");
    }
  }

  check(glyph(frame, 1, 1) == "│" && glyph(frame, 0, 2) == "─" && glyph(frame, 2, 1) == "─",
        "OHLC primary retains its stem, left open and right close glyphs");
  check(glyph(frame, 3, 0) == "⠉" && take(frame.at({3, 0})).style.foreground == traceStyle.foreground,
        "OHLC SUBCELL overlay uses Braille through the unoccupied gap instead of falling back with the primary");
}

void primaryLineKeepsPriorityOverGuides() {
  auto options = fineOptions(ChartMode::LINE);

  options.y_range = ChartRange{0, 100};
  options.line.foreground = RgbColor{80, 150, 255};

  const std::array<std::optional<Ohlc>, 7> samples{point(64), point(66), point(68), point(70),
                                                   point(72), point(74), point(76)};
  const CellStyle upperStyle{RgbColor{210, 190, 80}};
  const CellStyle lowerStyle{RgbColor{160, 150, 140}};
  const std::array<detail::ChartTraceValues, 2> guides{
    {{upperStyle, {70., 70., 70., 70., 70., 70., 70.}}, {lowerStyle, {30., 30., 30., 30., 30., 30., 30.}}}};
  const auto primary = draw(prepare({7, 5}, options, samples), {7, 5});
  const auto overlay = draw(prepare({7, 5}, options, samples, guides), {7, 5});
  std::size_t primaryCells{};

  for (int y = 0; y < 5; ++y) {
    for (int x = 0; x < 7; ++x) {
      const auto expected = take(primary.at({x, y}));

      if (expected.glyph == " ") {
        continue;
      }

      const auto actual = take(overlay.at({x, y}));

      ++primaryCells;
      check(actual.glyph == expected.glyph && actual.style == expected.style,
            "guide sharing a Braille cell preserves every primary LINE glyph and its blue style");
    }
  }

  check(primaryCells == 7, "continuous RSI-like primary line remains visible across the complete viewport width");
  check(glyph(overlay, 3, 3) != " " && take(overlay.at({3, 3})).style.foreground == lowerStyle.foreground,
        "guide remains visible in cells not occupied by the primary line");
}

void budgetsErrorsAndOwnedGlyphs() {
  auto options = fineOptions();
  const auto glyphs = take(detail::chartGlyphs(options.width_policy, options.glyph_set));
  const std::array<std::optional<Ohlc>, 1> sample{point(1)};

  options.max_prepared_cells = 7;

  const std::array<detail::ChartTraceValues, 1> trace{{{{}, {1.}}}};
  const auto rejected = detail::prepareChartPlot({2, 2}, options, sample, glyphs, trace);

  check(!rejected && rejected.error() == TreeError::INVALID_ARGUMENT, "budget includes primary plus every trace layer");

  options.max_prepared_cells = 8;

  check(bool(detail::prepareChartPlot({2, 2}, options, sample, glyphs, trace)), "exact layer budget is accepted");

  options.max_prepared_cells = 262144;

  const auto huge = detail::prepareChartPlot({std::numeric_limits<int>::max(), std::numeric_limits<int>::max()},
                                             options, {}, glyphs, {});
  const auto negative = detail::prepareChartPlot({-1, 3}, options, {}, glyphs, {});
  const auto empty = detail::prepareChartPlot({0, std::numeric_limits<int>::max()}, options, {}, glyphs, {});

  check(!huge && huge.error() == TreeError::INVALID_ARGUMENT,
        "huge viewport is rejected before allocation or multiplication");
  check(!negative && negative.error() == TreeError::INVALID_GEOMETRY, "negative viewport reports geometry error");
  check(empty && empty->cells.empty() && empty->glyphs.empty(), "zero extent produces an empty owning plot");

  auto brushes = std::make_shared<ChartBrushes>();

  brushes->body = "@";
  brushes->doji = "@";
  options.brushes = brushes;

  const auto owned = prepare({1, 2}, options, sample);

  brushes->body = "!";
  brushes->doji = "!";
  options.brushes.reset();
  brushes.reset();

  const auto frame = draw(owned, {1, 2});

  check(glyph(frame, 0, 1) == "@",
        "prepared glyph bytes and metadata survive source profile and temporary glyph destruction");

  Sink failure;

  failure.rejectAt = 0;

  auto result = detail::paintChartPlot(failure, {1, 2}, {}, owned);

  check(!result && result.error() == TreeError::WOULD_BLOCK && failure.calls == 1,
        "clear sink failure is propagated immediately");

  Sink textFailure;

  textFailure.rejectAt = 1;
  result = detail::paintChartPlot(textFailure, {1, 2}, {}, owned);

  check(!result && result.error() == TreeError::WOULD_BLOCK && textFailure.calls == 2,
        "cell sink failure is propagated without further submits");
}

void optionalForegroundInheritance() {
  detail::ChartPlot plot;

  plot.glyphs.push_back(take(GraphemeText::from("L")));
  plot.cells.push_back({{0, 0}, 0, {}});

  CellStyle background;

  background.foreground = RgbColor{12, 34, 56};
  background.background = RgbColor{220, 230, 240};

  const auto original = draw(plot, {1, 1}, background);

  check(!take(original.at({0, 0})).style.foreground,
        "existing prepared plots preserve their default foreground behavior");

  Sink inheriting;

  take(detail::paintChartPlot(inheriting, {1, 1}, background, plot, true));

  const auto themed = take(renderFullFrame({1, 1}, inheriting.commands));

  check(take(themed.at({0, 0})).style.foreground == background.foreground &&
          take(themed.at({0, 0})).style.background == background.background,
        "new label cells inherit absent foreground and background from the current surface theme");

  plot.cells[0].style.foreground = RgbColor{90, 80, 70};
  Sink explicitColor;

  take(detail::paintChartPlot(explicitColor, {1, 1}, background, plot, true));

  const auto colored = take(renderFullFrame({1, 1}, explicitColor.commands));

  check(take(colored.at({0, 0})).style.foreground == plot.cells[0].style.foreground,
        "surface theme inheritance preserves explicit series colors");
}
} // namespace

int main() {
  optionalForegroundInheritance();
  halfRowBodiesAndWicks();
  gapsClippingAndBoundedColumns();
  braillePrecisionAndLineClipping();
  tracePriorityGapsAndScale();
  barStylesAndBackground();
  fallbackMatchesCellGeometry();
  ohlcPrimaryKeepsCellAndBrailleOverlay();
  primaryLineKeepsPriorityOverGuides();
  budgetsErrorsAndOwnedGlyphs();

  return failures ? 1 : 0;
}
