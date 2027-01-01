// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include "../gallery/common.hpp"
#include <portals/progress_fill.hpp>
#include <portals/spinner_presets.hpp>
#include <portals/ui_lyra.hpp>
#include <portals/ui_style.hpp>

#include <algorithm>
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
  /** @brief Own four pages of bounded loading indicators and their scheduler scope.
   * @param light Select the light palette instead of the dark palette.
   * @param ascii Use portable ASCII fallback for all indicators.
   * @param reduced Keep indicators stationary for reduced motion.
   * @param seconds Automatic exit delay; zero disables the deadline.
   * @param page Initial page in the range zero through three.
   */
  LoadingGallery(bool light, bool ascii, bool reduced, int seconds, int page)
      : light_(light), ascii_(ascii), reduced_(reduced), page_(page), elapsed_(reduced ? REDUCED_ELAPSED_MS : 0), scene_(ui::scene([this](ManagedScene &, Application &) {
          return content();
        })) {
    scene_.configure([this, seconds](ManagedScene &owner, Application &app) {
      owner_ = &owner;
      app_ = &app;
      scope_ = example::take(app.scheduler().makeScope());
      example::take(owner.theme(light_ ? catppuccinLatteTheme() : nordTheme()));
      last_ = app.now();

      selectPage();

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
    scene_.onKey("F3", [this] {
      page_ = (page_ + PAGE_COUNT - 1) % PAGE_COUNT;
      selectPage();
    });
    scene_.onKey("F4", [this] {
      page_ = (page_ + 1) % PAGE_COUNT;
      selectPage();
    });
    scene_.onKey({key::Chord{InputKey::CHARACTER, U' '}}, [this] {
      paused_ = !paused_;
      timer_ = {};
      last_ = app_->now();

      for (const auto &spinner : spinnerRefs_) {
        example::take(setSpinnerActive(app_->tree(), spinner.node(), !paused_));
      }

      updateStatus();

      if (page_ == 0 && !paused_ && !reduced_) {
        schedule();
      }
    });
    scene_.onKey("F6", [this] {
      timer_ = {};
      elapsed_ = reduced_ ? REDUCED_ELAPSED_MS : 0;
      last_ = app_->now();
      paused_ = false;

      publishProgress();
      selectPage();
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

  /** @brief Borrow the owned scene for checking or running the example.
   * @return Scene whose callbacks remain valid for this stationary gallery's lifetime.
   */
  ui::Scene &scene() noexcept {
    return scene_;
  }

private:
  static constexpr int PAGE_COUNT = 4;
  static constexpr std::size_t PAGE_SIZE = 12;
  static constexpr SchedulerTime CADENCE_MS = 34;
  static constexpr SchedulerTime LOAD_MS = 12000;
  static constexpr SchedulerTime REDUCED_ELAPSED_MS = LOAD_MS * 3 / 8;

  ui::Description<Row> fillRow(std::size_t index) {
    GaugeOptions options;

    options.fill = static_cast<ProgressFill>(index + 1);
    options.glyphs = ascii_ ? PrimitiveGlyphs::ASCII : PrimitiveGlyphs::UNICODE_GLYPHS;

    return ui::hbox(ui::label(FILL_NAMES[index]).width(10), ui::gauge(gauges_[index], static_cast<double>(elapsed_) / LOAD_MS, options).flexX()).height(1);
  }

  template <std::size_t... Indices>
  ui::Description<Column> fillRows(std::index_sequence<Indices...>) {
    return ui::vbox(fillRow(Indices)...);
  }

  ui::Description<Row> spinnerRow(std::size_t index) {
    const auto name = ACTIVITY_SPINNER_NAMES[index];
    auto options = example::take(activitySpinnerOptions(name, ascii_));

    options.reducedMotion = reduced_;

    return ui::hbox(ui::label(spinnerLabels_[index], name).width(18),
                    ui::spinner(spinnerRefs_[index], std::move(options)).flexX())
      .reference(spinnerRows_[index])
      .height(1);
  }

  template <std::size_t... Indices>
  ui::Description<Column> spinnerRows(std::index_sequence<Indices...>) {
    return ui::vbox(spinnerRow(Indices)...);
  }

  void updateStatus() {
    status_.text() = page_ == 0 ? std::format("Bars: {:.1f}%{}", static_cast<double>(elapsed_) / LOAD_MS * 100,
                                              elapsed_ == LOAD_MS ? " | Complete" : paused_ ? " (paused)"
                                                                                            : "")
                                : std::format("Spinners {}/3{}", page_, paused_ ? " (paused)" : "");
  }

  void selectPage() {
    timer_ = {};
    last_ = app_->now();

    example::take(app_->tree().setVisible(bars_.node(), page_ == 0));
    example::take(app_->tree().setVisible(spinners_.node(), page_ != 0));

    if (page_ != 0) {
      const auto first = static_cast<std::size_t>(page_ - 1) * PAGE_SIZE;

      for (std::size_t i = 0; i < PAGE_SIZE; ++i) {
        const auto visible = first + i < ACTIVITY_SPINNER_NAMES.size();

        example::take(app_->tree().setVisible(spinnerRows_[i].node(), visible));

        if (visible) {
          const auto name = ACTIVITY_SPINNER_NAMES[first + i];
          auto options = example::take(activitySpinnerOptions(name, ascii_));

          options.reducedMotion = reduced_;
          options.active = !paused_;

          example::take(setSpinner(app_->tree(), spinnerRefs_[i].node(), options));
          spinnerLabels_[i].text() = name;
        }
      }
    } else if (!paused_ && !reduced_ && elapsed_ < LOAD_MS) {
      schedule();
    }

    updateStatus();
  }

  ui::Description<Column> content() {
    FrameOptions frame;

    frame.pattern = FramePattern::ROUNDED;
    frame.title = " Loading gallery ";
    frame.titleDecoration = TitleDecoration::SQUARE;

    return ui::vbox(ui::label(status_, "Bars: 0.0%"),
                    fillRows(std::make_index_sequence<FILL_NAMES.size()>{}).reference(bars_),
                    spinnerRows(std::make_index_sequence<PAGE_SIZE>{}).reference(spinners_), ui::spacer(),
                    ui::label("F2 theme | F3/F4 page"), ui::label("F6 restart | Space pause"), ui::label("F10 quit"))
      .framed(frame)
      .flex();
  }

  void publishProgress() {
    const auto fraction = static_cast<double>(elapsed_) / LOAD_MS;

    for (const auto &gauge : gauges_) {
      example::take(gauge.value(fraction));
    }

    updateStatus();
  }

  void schedule() {
    if (paused_ || reduced_ || elapsed_ == LOAD_MS) {
      return;
    }

    timer_ = example::take(app_->scheduler().at(scope_, app_->now() + CADENCE_MS, [this] {
      const auto now = app_->now();

      // Saturate before adding: a delayed frame still publishes exactly one, never wraps to zero.
      elapsed_ += std::min(now - last_, LOAD_MS - elapsed_);
      last_ = now;
      publishProgress();
      schedule();
    }));
  }

  bool light_{}, ascii_{}, reduced_{}, paused_{};
  int page_{};
  Application *app_{};
  ManagedScene *owner_{};
  std::array<ui::Ref<Gauge>, 12> gauges_;
  std::array<ui::Ref<Spinner>, PAGE_SIZE> spinnerRefs_;
  std::array<ui::Ref<Label>, PAGE_SIZE> spinnerLabels_;
  std::array<ui::Ref<Row>, PAGE_SIZE> spinnerRows_;
  ui::Ref<Column> bars_, spinners_;
  ui::Ref<Label> status_;
  UiScope scope_;
  Subscription timer_, timeout_;
  SchedulerTime last_{}, elapsed_{};
  ui::Scene scene_;
};
} // namespace

/** @brief Help and validation complete before constructing a scene or opening a terminal. */
int main(int argc, char **argv) {
  bool help{}, check{}, ascii{}, reduced{};
  std::string theme = "dark";
  int seconds{};
  int page{};
  auto cli = lyra::cli()
    | lyra::opt(check)["--check"]("Prepare bindings and close without opening a terminal")
    | lyra::opt(theme, "theme")["--theme"]("dark (default) or light").choices("dark", "light")
    | lyra::opt(page, "page")["--page"]("Initial page 0 bars (default), 1..3 spinners")
    | lyra::opt(ascii)["--ascii"]("Use portable ASCII ramps and spinner cycles")
    | lyra::opt(reduced)["--reduced-motion"]("Show static progress and spinners without animation")
    | lyra::opt(seconds, "seconds")["--seconds"]("Exit after 1..3600 seconds; default 0 waits")
    | lyra::help(help).description("Loading gallery: twelve fill ramps and34 activity spinners. No files or network. "
                                   "Fills run from 0 to 100% and hold. F2 theme, F3/F4 page, F6 restart, Space pause, F10 quit. Exit 0 success/help, 1 runtime failure, 2 invalid arguments.");

  const auto parsed = cli.parse({argc, argv});

  if (!parsed || seconds < 0 || seconds > 3600 || page < 0 || page >= 4) {
    std::cerr << "Invalid arguments\n"
              << cli;

    return 2;
  }

  if (help) {
    std::cout << cli;

    return 0;
  }

  try {
    LoadingGallery demo(theme == "light", ascii, reduced, seconds, page);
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
