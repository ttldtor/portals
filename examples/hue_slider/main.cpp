// Copyright (c) 2027 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include "../gallery/common.hpp"
#include <portals/ui_lyra.hpp>
#include <portals/ui_style.hpp>

#include <array>
#include <format>
#include <iostream>

namespace {
using namespace portals;

/** @brief Small one-row color preview for the hue slider example. */
class HueSwatch final : public SizedWidget {
public:
  /** @param color Initial owning RGB sample. */
  explicit HueSwatch(RgbColor color) : color_(color) {}

  /** @copydoc Widget::measure */
  std::expected<CellSize, TreeError> measure(CellSize) override {
    return CellSize{5, 1};
  }

  /** @copydoc Widget::arrange */
  std::expected<void, TreeError> arrange(CellRect allocation) override {
    const auto bounds = CellRect::from({}, allocation.size());

    if (!bounds) {
      return std::unexpected(TreeError::INVALID_GEOMETRY);
    }

    bounds_ = *bounds;

    return {};
  }

  /** @copydoc Widget::paint */
  std::expected<void, TreeError> paint(PaintContext &context) override {
    const auto command = std::array<RenderCommand, 1>{FillCommand{bounds_, bounds_, CellStyle{.background = color_}}};

    return context.submit(command);
  }

  /** @brief Change the RGB sample inside the owner's checked edit.
   * @param color New owning RGB sample; the caller handles paint invalidation.
   */
  void sample(RgbColor color) noexcept {
    color_ = color;
  }

private:
  RgbColor color_;
  CellRect bounds_;
};

constexpr double HUE_DEGREES = 360;

int runHueSlider(bool light) {
  ui::Ref<Slider> hue;
  ui::Ref<Label> caption;
  ui::Ref<HueSwatch> swatch;
  Application *app = nullptr;
  ManagedScene *owner = nullptr;

  auto scene = ui::scene(ui::vbox(
    ui::label("Hue").width(3),
    ui::slider(hue, 0).range(0, HUE_DEGREES).skin(SliderSkin::HUE),
    ui::hbox(ui::custom<HueSwatch>(swatch, sliderHueColor(0)), ui::label(caption, "0 deg  #FF0000")),
    ui::label("Arrows or click to adjust"), ui::label("F2 theme | F10 quit"))
    .maxWidth(32).framed("rounded", "Hue slider"));

  scene.configure([&](ManagedScene &sceneOwner, Application &application) {
    app = &application;
    owner = &sceneOwner;
    example::take(owner->theme(light ? catppuccinLatteTheme() : nordTheme()));
  });
  scene.onKey("F2", [&] {
    light = !light;
    example::take(owner->theme(light ? catppuccinLatteTheme() : nordTheme()));
  });

  return scene
    | ui::onChange(hue, [&](double value) {
        const auto color = sliderHueColor(value / HUE_DEGREES);
        caption.text() = std::format("{:.0f} deg  #{:02X}{:02X}{:02X}", value, color.red, color.green, color.blue);

        example::take(app->tree().edit(swatch.node(), [color](HueSwatch &preview) {
          preview.sample(color);
        }));
        example::take(app->tree().invalidate(swatch.node(), Invalidation::PAINT));
      })
    | ui::onKey("F10 | Ctrl+C", ui::quit)
    | ui::runApp();
}
} // namespace

/** @brief Open the interactive native hue slider example after validating its CLI.
 * @return Zero for help or normal exit, one on runner failure, two for invalid arguments.
 */
int main(int argc, char **argv) {
  bool help{};
  std::string theme{"dark"};
  auto cli = lyra::cli()
    | lyra::opt(theme, "theme")["--theme"]("dark (default) or light").choices("dark", "light")
    | lyra::help(help).description("Hue slider: adjust the color with arrows or the pointer. "
                                  "F2 switches theme and F10 quits. Only the terminal is used. "
                                  "Exit 0 success/help, 1 runtime failure, 2 invalid arguments.");

  if (!cli.parse({argc, argv})) {
    std::cerr << cli;

    return 2;
  }

  if (help) {
    std::cout << cli;

    return 0;
  }

  return runHueSlider(theme == "light");
}
