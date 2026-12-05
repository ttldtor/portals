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
  std::optional<double> sma20, sma100, rsi;
};

/** @brief Finite synthetic provider; indicators are ready before views read a range. */
class Market final : public ModelSnapshot<Quote> {
public:
  static constexpr std::size_t COUNT = 160;
  static constexpr std::size_t VISIBLE = 32;
  static constexpr std::size_t FAST_PERIOD = 20;
  static constexpr std::size_t SLOW_PERIOD = 100;
  static constexpr std::size_t RSI_PERIOD = 14;

  explicit Market(std::uint64_t revision) : ModelSnapshot(revision, COUNT) {
    double sum20{}, sum100{}, gain{}, loss{};
    double previous = 100;

    for (std::size_t i = 0; i < COUNT; ++i) {
      const auto phase = static_cast<double>(i) + static_cast<double>(revision) * 0.3;
      const auto close = 100 + 0.07 * static_cast<double>(i) + 2 * std::sin(phase * 0.35);
      const auto delta = close - previous;
      auto &quote = rows_[i].value;

      rows_[i].id = {i + 1, 1};
      quote.price = {previous, std::max(previous, close) + 0.6, std::min(previous, close) - 0.6, close};
      quote.volume = 30 + 80 * std::abs(std::sin(phase * 0.7));
      sum20 += close;
      sum100 += close;

      if (i >= FAST_PERIOD) {
        sum20 -= rows_[i - FAST_PERIOD].value.price.close;
      }

      if (i >= SLOW_PERIOD) {
        sum100 -= rows_[i - SLOW_PERIOD].value.price.close;
      }

      if (i + 1 >= FAST_PERIOD) {
        quote.sma20 = sum20 / FAST_PERIOD;
      }

      if (i + 1 >= SLOW_PERIOD) {
        quote.sma100 = sum100 / SLOW_PERIOD;
      }

      if (i > 0 && i <= RSI_PERIOD) {
        gain += std::max(0.0, delta) / RSI_PERIOD;
        loss += std::max(0.0, -delta) / RSI_PERIOD;
      } else if (i > RSI_PERIOD) {
        gain = (gain * (RSI_PERIOD - 1) + std::max(0.0, delta)) / RSI_PERIOD;
        loss = (loss * (RSI_PERIOD - 1) + std::max(0.0, -delta)) / RSI_PERIOD;
      }

      if (i >= RSI_PERIOD) {
        quote.rsi = loss == 0 ? (gain == 0 ? 50 : 100) : 100 - 100 / (1 + gain / loss);
      }

      previous = close;
    }
  }

  ModelRows<Quote> read(RowRange range) const override {
    return {RangeState::READY, std::span(rows_).subspan(static_cast<std::size_t>(range.first), range.count), {}};
  }

private:
  std::array<ModelRow<Quote>, COUNT> rows_{};
};

/** @brief Reuse the same domain window and horizontal bucket geometry in every panel. */
ui::ChartConfig<Quote> plot(ChartMode mode, ChartRange scale) {
  ui::ChartConfig<Quote> config;

  config.options.mode = mode;
  config.options.y_range = scale;
  config.options.glyph_set = ChartGlyphSet::BOX_DRAWING;
  config.options.resolution = ChartResolution::SUBCELL;
  config.options.column_width = mode == ChartMode::LINE ? 3 : 1;
  config.options.candle_gap = 2;
  config.options.line.foreground = RgbColor{83, 139, 161};
  config.options.rising.foreground = RgbColor{85, 151, 112};
  config.options.falling.foreground = RgbColor{208, 102, 113};
  config.first = [] {
    return Market::COUNT - Market::VISIBLE;
  };

  return config;
}

/** @brief Add a labelled Y gutter without changing the shared plot width. */
template <class Description>
auto axis(Description content, std::string_view top, std::string_view middle, std::string_view bottom,
          std::int32_t height, std::string_view title) {
  const auto upperGap = (height - 2) / 2;

  return ui::hbox(ui::vbox(ui::label(top), ui::spacing(upperGap), ui::label(middle), ui::spacing(height - 3 - upperGap),
                           ui::label(bottom))
                    .width(8)
                    .height(height),
                  std::move(content).width(96).height(height))
    .fitWidth()
    .framed("rounded", title);
}

/** @brief A financial desk with half-row candles, MA overlays and aligned volume/RSI.
 * @return Standard runner status after terminal restoration and cleanup.
 */
int main() {
  // clang-format off
  return [] {
    ui::Ref<ThemeSelector> themes;
    ui::Ref<Label> status;
    ui::Ref<Button> advance;
    auto revision = std::make_shared<std::uint64_t>(1);

    return ui::scene([=](ManagedScene &owner) {
      return owner.model<Quote>(std::make_shared<Market>(*revision)).transform([=](auto model) {
        auto prices = plot(ChartMode::CANDLES, {100, 114});
        prices.traces = {
          {&Quote::sma20, {RgbColor{155, 126, 39}, {}, false, false, false}},
          {&Quote::sma100, {RgbColor{173, 116, 183}, {}, false, false, false}}};
        auto volume = plot(ChartMode::BARS, {0, 120});
        volume.color = [](const Quote &q) {
          return CellStyle{q.price.close >= q.price.open ? RgbColor{85, 151, 112} : RgbColor{208, 102, 113},
            {}, false, false, false};
        };
        auto momentum = plot(ChartMode::LINE, {0, 100});
        momentum.traces = {
          {[](const Quote &) { return std::optional{30.0}; }, {RgbColor{115, 122, 137}, {}, false, false, false}},
          {[](const Quote &) { return std::optional{70.0}; }, {RgbColor{115, 122, 137}, {}, false, false, false}}};
        const auto next = [=]() -> std::expected<void, ManagedError> {
          auto publisher = model.publisher();
          if (!publisher) {
            return std::unexpected(ManagedError{ManagedPhase::STATE, {}, publisher.error(), {}, {}});
          }
          auto accepted = publisher->publish(std::make_shared<Market>(*revision + 1));
          if (!accepted) {
            return std::unexpected(ManagedError{ManagedPhase::INPUT, {},
              ApplicationError{.phase = ApplicationPhase::DISPATCH, .cause = accepted.error(), .restoration = {}}, {}, {}});
          }
          ++*revision;
          status.text() = std::format("Snapshot {} | last 32 of 160 buckets | synthetic data", *revision);
          return {};
        };

        return ui::vbox(
          ui::hbox(LinearOptions{.gap = 2, .padding = {}}, ui::label("SYNTH | 15-minute buckets | SMA20 + SMA100"),
            ui::button(advance, "Next snapshot [F2]", next),
            ui::button("Themes", [themes] { return themes.requestOpen(); })).fitWidth(),
          axis(ui::chart(model, &Quote::price, std::move(prices)),
            "114.00", "107.00", "100.00", 14, "Price | candles + moving averages"),
          ui::hbox(ui::spacing(9), ui::label("09:30").width(24), ui::label("11:30").width(24),
            ui::label("13:30").width(24), ui::label("15:30").width(24)).fitWidth(),
          axis(ui::chart(model, [](const Quote &q) {
              return std::optional{Ohlc{q.volume, q.volume, q.volume, q.volume}};
            }, std::move(volume)), "120", "60", "0", 5, "Volume | same candle columns and direction colors"),
          axis(ui::chart(model, [](const Quote &q) -> std::optional<Ohlc> {
              return q.rsi ? std::optional{Ohlc{*q.rsi, *q.rsi, *q.rsi, *q.rsi}} : std::nullopt;
            }, std::move(momentum)), "100", "50", "0", 7, "RSI(14) | guides at 30 and 70"),
          ui::label(status, "Snapshot 1 | last 32 of 160 buckets | synthetic data"),
          ui::label("SMA20: gold | SMA100: purple | green/red: close relative to open"),
          ui::label("F2: publish next snapshot | Tab: controls | F10: quit"))
          .maxWidth(110).fitHeight();
      });
    }, ui::themeSelector(themes, {{"nord", "Nord", nordTheme},
                                 {"latte", "Latte", catppuccinLatteTheme}}))
      | ui::theme(nordTheme())
      | ui::onKey("F2", [advance] { return advance.activate(); })
      | ui::onKey("F10 | Ctrl+C", ui::quit);
  } | ui::runApp();
  // clang-format on
}
