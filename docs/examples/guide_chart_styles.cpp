// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/ui.hpp>
#include <portals/ui_style.hpp>

#include <array>
#include <cmath>
#include <format>

using namespace portals;

struct Quote {
  Ohlc price;
  double volume;
};

/** @brief Small immutable market snapshot shared by every chart in the desk. */
class Prices final : public ModelSnapshot<Quote> {
public:
  explicit Prices(std::uint64_t revision) : ModelSnapshot(revision, COUNT) {
    for (std::size_t i = 0; i < COUNT; ++i) {
      const auto phase = static_cast<double>(i + revision);
      const auto open = 100 + 5 * std::sin(phase);
      const auto close = 100 + 6 * std::cos(phase * 1.3);

      rows_[i] = {{i + 1, 1},
                  {{open, std::max(open, close) + 2, std::min(open, close) - 2, close},
                   30 + 80 * std::abs(std::sin(phase * 0.7))}};
    }
  }

  ModelRows<Quote> read(RowRange range) const override {
    return {RangeState::READY, std::span(rows_).subspan(static_cast<std::size_t>(range.first), range.count), {}};
  }

private:
  static constexpr std::size_t COUNT = 10;
  std::array<ModelRow<Quote>, COUNT> rows_{};
};

/** @brief One plot with explicit scale, legend and bounded bucket spacing. */
auto panel(ManagedModel<Quote> model, ChartMode mode, ChartGlyphSet glyphs, std::string_view title,
           std::string_view legend, bool volume = false, std::shared_ptr<const ChartBrushes> brushes = {}) {
  ChartOptions options;

  options.mode = mode;
  options.y_range = volume ? ChartRange{0, 120} : ChartRange{90, 110};
  options.line.foreground = RgbColor{106, 136, 192};
  options.rising.foreground = RgbColor{85, 151, 112};
  options.falling.foreground = RgbColor{208, 102, 113};
  options.glyph_set = glyphs;
  options.candle_gap = 1;
  options.column_width = mode == ChartMode::LINE ? 4 : 3;
  options.brushes = std::move(brushes);

  return ui::vbox(ui::label(legend),
                  ui::chart(
                    model,
                    [volume](const Quote &quote) {
                      return std::optional{volume ? Ohlc{quote.volume, quote.volume, quote.volume, quote.volume}
                                                  : quote.price};
                    },
                    options)
                    .height(8))
    .width(42)
    .height(11)
    .framed("rounded", title);
}

/** @brief Compare prices, OHLC ticks and volume using one model and six presentations.
 * @return Runner status after terminal restoration and scene cleanup.
 */
int main() {
  // clang-format off
  return [] {
    ui::Ref<ThemeSelector> themes;
    ui::Ref<Label> status;
    ui::Ref<Button> advance;
    auto revision = std::make_shared<std::uint64_t>(1);
    auto custom = std::make_shared<const ChartBrushes>(ChartBrushes{
      .line = "·", .wick = "╎", .body = "▒", .doji = "─", .tick = "─"});

    return ui::scene([=](ManagedScene &owner) {
      return owner.model<Quote>(std::make_shared<Prices>(*revision)).transform([=](auto model) {
        const auto next = [=]() -> std::expected<void, ManagedError> {
          auto publisher = model.publisher();
          if (!publisher) { return std::unexpected(ManagedError{ManagedPhase::STATE, {}, publisher.error(), {}, {}}); }
          auto accepted = publisher->publish(std::make_shared<Prices>(*revision + 1));
          if (!accepted) { return std::unexpected(ManagedError{ManagedPhase::STATE, {}, ApplicationError{.phase = ApplicationPhase::DISPATCH, .cause = accepted.error(), .restoration = {}}, {}, {}}); }
          ++*revision;
          status.text() = std::format("Snapshot {} | all plots share the same ten buckets", *revision);
          return {};
        };

        return ui::vbox(
          ui::hbox(LinearOptions{.gap = 2, .padding = {}}, ui::label("Market desk | ten synthetic time buckets"),
            ui::button(advance, "Next snapshot [F2]", next),
            ui::button("Themes", [themes] { return themes.requestOpen(); })).fitWidth(),
          ui::grid(
            panel(model, ChartMode::LINE, ChartGlyphSet::ASCII,
              "Closing price / line", "Price 90..110 | connected close values"),
            panel(model, ChartMode::CANDLES, ChartGlyphSet::BOX_DRAWING,
              "Candles / box drawing", "Price 90..110 | body: open to close"),
            panel(model, ChartMode::OHLC, ChartGlyphSet::ASCII,
              "OHLC / ASCII", "Price 90..110 | left: open, right: close"),
            panel(model, ChartMode::OHLC, ChartGlyphSet::BLOCKS,
              "OHLC / heavy strokes", "Price 90..110 | stem: low to high"),
            panel(model, ChartMode::BARS, ChartGlyphSet::BLOCKS,
              "Volume / bars", "Volume 0..120 | filled from zero", true),
            panel(model, ChartMode::CANDLES, ChartGlyphSet::ASCII,
              "Candles / custom profile", "90..110 | shaded body / dotted wick", false, custom))
              .columns(2).columnGap(2).rowGap(1).fitWidth().fitHeight(),
          ui::label(status, "Snapshot 1 | all plots share the same ten buckets"),
          ui::label("Green: close >= open | red: close < open | volume uses its own scale"),
          ui::label("F2: publish next snapshot | Tab: controls | F10: quit"))
          .maxWidth(94).fitHeight();
      });
    }, ui::themeSelector(themes, {{"nord", "Nord", nordTheme},
                                 {"latte", "Latte", catppuccinLatteTheme}}))
      | ui::theme(nordTheme())
      | ui::onKey("F2", [advance] { return advance.activate(); })
      | ui::onKey("F10 | Ctrl+C", ui::quit);
  } | ui::runApp();
  // clang-format on
}
