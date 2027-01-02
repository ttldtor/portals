// Copyright (c) 2027 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include "../gallery/common.hpp"
#include <portals/range_slider.hpp>
#include <portals/ui_lyra.hpp>
#include <portals/ui_style.hpp>

#include <format>
#include <iostream>
#include <memory>
#include <optional>

namespace {
using namespace portals;

/** @brief Keep the range source and subscriptions alive until the scene stops. */
int runRangeSlider(bool light) {
  ui::Ref<RangeSlider> range;
  ui::Ref<Label> values;
  ManagedScene *owner = nullptr;
  std::shared_ptr<Property<NumericInterval>> model;
  std::optional<RangeSliderBinding> binding;
  Subscription observer;

  auto scene = ui::scene([=](ManagedScene &, Application &app) {
    return ui::vbox(
             ui::custom<RangeSlider>(range, app.widthPolicy(), RangeSliderOptions{.preferredWidth = 28}),
             ui::label(values, "20 - 80"),
             ui::label("Space: choose handle"),
             ui::label("Arrows or drag: adjust"),
             ui::label("F2 theme | F10 quit"))
      .maxWidth(32)
      .framed("rounded", "Range slider");
  });

  scene.configure([&](ManagedScene &sceneOwner, Application &app) {
    owner = &sceneOwner;
    example::take(owner->theme(light ? catppuccinLatteTheme() : nordTheme()));
    example::take(owner->style(range.node(), {.type = "Slider", .classes = {"range-slider"}}));

    const auto initial = example::take(NumericInterval::create(20, 80, {.minimum = 0, .maximum = 100, .step = 5}));
    model = example::take(Property<NumericInterval>::create(app.tree(), range.node(), initial, Invalidation::PAINT));
    binding.emplace(example::take(owner->bindRangeSlider(range.node(), model)));
    observer = example::take(model->observe(values.node(), [values](Label &, auto event) {
      values.text() = std::format("{:.0f} - {:.0f}", event->value.lower(), event->value.upper());
    }));
  });
  scene.onKey("F2", [&] {
    light = !light;
    example::take(owner->theme(light ? catppuccinLatteTheme() : nordTheme()));
  });
  scene.onKey("F10 | Ctrl+C", ui::quit);
  scene.onStop([&] {
    observer = {};
    binding.reset();
    model.reset();
  });

  return scene | ui::runApp();
}
} // namespace

/** @brief Run the range slider example after validating its command line.
 * @return Zero for help or normal exit, one on runner failure, two for invalid arguments.
 */
int main(int argc, char **argv) {
  bool help{};
  std::string theme{"dark"};
  auto cli = lyra::cli()
    | lyra::opt(theme, "theme")["--theme"]("dark (default) or light").choices("dark", "light")
    | lyra::help(help).description("Range slider: select a handle with Space and adjust with arrows or the pointer. "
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

  return runRangeSlider(theme == "light");
}
