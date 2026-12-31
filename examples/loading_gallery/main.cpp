// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include "../gallery/common.hpp"
#include <portals/progress_fill.hpp>
#include <portals/ui_lyra.hpp>
#include <portals/ui_style.hpp>

#include <array>
#include <format>
#include <iostream>
#include <utility>

namespace {
using namespace portals;
constexpr std::array<std::string_view, 12> FILL_NAMES{
  "eighths", "arrow", "pies", "shade", "tiles", "bubbles", "braille", "lines", "stars", "rise", "dots", "sticks"};

// Keep callback targets stationary until the scene has closed its scheduler scope.
class LoadingGallery {
public:
  LoadingGallery(bool light, bool ascii, bool reduced, int seconds)
      : light_(light), ascii_(ascii), reduced_(reduced), scene_(ui::scene([this](ManagedScene &, Application &) {
          return content();
        })) {
    scene_.configure([this, seconds](ManagedScene &owner, Application &app) {
      owner_ = &owner;
      app_ = &app;
      scope_ = example::take(app.scheduler().makeScope());
      example::take(owner.theme(light_ ? catppuccinLatteTheme() : nordTheme()));
      last_ = app.now();

      if (!reduced_) {
        schedule();
      }

      if (seconds > 0) {
        timeout_ = example::take(app.scheduler().at(scope_, app.now() + static_cast<SchedulerTime>(seconds) * 1000,
                                                    [this] {
                                                      app_->requestStop();
                                                    }));
      }
    });
    scene_.onKey("F2", [this] {
      light_ = !light_;
      example::take(owner_->theme(light_ ? catppuccinLatteTheme() : nordTheme()));
    });
    scene_.onKey({key::Chord{InputKey::CHARACTER, U' '}}, [this] {
      paused_ = !paused_;
      timer_ = {};
      last_ = app_->now();
      status_.text() = paused_ ? "Paused" : "Progress";

      if (!paused_ && !reduced_) {
        schedule();
      }
    });
    scene_.onKey("F10 | Ctrl+C", ui::quit);
    scene_.onStop([this] {
      timer_ = {};
      timeout_ = {};
      static_cast<void>(scope_.close());
    });
  }

  LoadingGallery(const LoadingGallery &) = delete;
  LoadingGallery &operator=(const LoadingGallery &) = delete;

  ui::Scene &scene() noexcept {
    return scene_;
  }

private:
  static constexpr SchedulerTime CADENCE_MS = 34;
  static constexpr SchedulerTime CYCLE_MS = 12000;

  ui::Description<Row> fillRow(std::size_t index) {
    GaugeOptions options;

    options.fill = static_cast<ProgressFill>(index + 1);
    options.glyphs = ascii_ ? PrimitiveGlyphs::ASCII : PrimitiveGlyphs::UNICODE_GLYPHS;

    return ui::hbox(ui::label(FILL_NAMES[index]).width(10), ui::gauge(gauges_[index], .375, options).flexX()).height(1);
  }

  template <std::size_t... Indices>
  ui::Description<Column> fillRows(std::index_sequence<Indices...>) {
    return ui::vbox(fillRow(Indices)...);
  }

  ui::Description<Column> content() {
    FrameOptions frame;

    frame.pattern = FramePattern::ROUNDED;
    frame.title = " Loading gallery ";
    frame.titleDecoration = TitleDecoration::SQUARE;

    return ui::vbox(ui::label(status_, "Progress: 37.5%"),
                    fillRows(std::make_index_sequence<FILL_NAMES.size()>{}), ui::spacer(),
                    ui::label("F2 theme | Space pause"), ui::label("F10 quit"))
      .framed(frame)
      .flex();
  }

  void schedule() {
    timer_ = example::take(app_->scheduler().at(scope_, app_->now() + CADENCE_MS, [this] {
      const auto now = app_->now();

      elapsed_ = (elapsed_ + now - last_) % CYCLE_MS;
      last_ = now;

      const auto fraction = static_cast<double>(elapsed_) / CYCLE_MS;

      for (const auto &gauge : gauges_) {
        example::take(gauge.value(fraction));
      }

      status_.text() = std::format("Progress: {:.1f}%", fraction * 100);
      schedule();
    }));
  }

  bool light_{}, ascii_{}, reduced_{}, paused_{};
  Application *app_{};
  ManagedScene *owner_{};
  std::array<ui::Ref<Gauge>, 12> gauges_;
  ui::Ref<Label> status_;
  UiScope scope_;
  Subscription timer_, timeout_;
  SchedulerTime last_{}, elapsed_{CYCLE_MS * 3 / 8};
  ui::Scene scene_;
};
} // namespace

/** @brief Help and validation complete before constructing a scene or opening a terminal. */
int main(int argc, char **argv) {
  bool help{}, check{}, ascii{}, reduced{};
  std::string theme = "dark";
  int seconds{};
  auto cli = lyra::cli()
    | lyra::opt(check)["--check"]("Prepare bindings and close without opening a terminal")
    | lyra::opt(theme, "theme")["--theme"]("dark (default) or light").choices("dark", "light")
    | lyra::opt(ascii)["--ascii"]("Use portable ASCII fill ramps")
    | lyra::opt(reduced)["--reduced-motion"]("Show static progress without animation")
    | lyra::opt(seconds, "seconds")["--seconds"]("Exit after 1..3600 seconds; default 0 waits")
    | lyra::help(help).description("Loading gallery: twelve native fill ramps. No files or network. "
                                   "F2 theme, Space pause, F10 quit. Exit 0 success/help, 1 runtime failure, 2 invalid arguments.");

  const auto parsed = cli.parse({argc, argv});

  if (!parsed || seconds < 0 || seconds > 3600) {
    std::cerr << "Invalid arguments\n"
              << cli;

    return 2;
  }

  if (help) {
    std::cout << cli;

    return 0;
  }

  try {
    LoadingGallery demo(theme == "light", ascii, reduced, seconds);
    const auto result = check ? demo.scene().prepareChecked().and_then([&] {
      return demo.scene().close();
    })
                              : demo.scene().run().transform([](const auto &) {
                                });

    if (!result) {
      ui::SceneReport report;

      report.failure = result.error();
      ui::reportToStderr(report);

      return 1;
    }

    return 0;
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';

    return 1;
  }
}
