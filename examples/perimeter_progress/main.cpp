// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include "../gallery/common.hpp"
#include <portals/progress_animation.hpp>
#include <portals/ui_lyra.hpp>
#include <portals/ui_style.hpp>

#include <chrono>
#include <format>
#include <iostream>

namespace {
using namespace portals;

/** @brief Stationary example; its UI scope is closed before callbacks can outlive the scene. */
class ProgressDemo {
public:
  /** @param light Initial palette. @param seconds Optional automatic exit; zero waits for the user. */
  ProgressDemo(bool light, int seconds)
      : light_(light), scene_(ui::scene([this](ManagedScene &, Application &) {
          return content();
        })) {
    scene_.applicationOptions([] {
      ApplicationOptions options;

      options.framesPerSecond = 60;

      return options;
    });
    scene_.configure([this, seconds](ManagedScene &owner, Application &app) {
      app_ = &app;
      owner_ = &owner;
      scope_ = example::take(app.scheduler().makeScope());
      example::take(owner.theme(light_ ? catppuccinLatteTheme() : nordTheme()));
      last_ = app.now();
      schedule();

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
      pause();
    });
    scene_.onKey("F5", [this] {
      restart(ProgressMode::DETERMINATE);
    });
    scene_.onKey("F6", [this] {
      restart(ProgressMode::INDETERMINATE);
    });
    scene_.onKey("F7", [this] {
      finish(ProgressMode::FAILED);
    });
    scene_.onKey("F8", [this] {
      finish(ProgressMode::CANCELLED);
    });
    scene_.onKey("F10 | Ctrl+C", ui::quit);
    scene_.onStop([this] {
      timer_ = {};
      timeout_ = {};
      static_cast<void>(scope_.close());
    });
  }

  ProgressDemo(const ProgressDemo &) = delete;
  ProgressDemo &operator=(const ProgressDemo &) = delete;
  ProgressDemo(ProgressDemo &&) = delete;
  ProgressDemo &operator=(ProgressDemo &&) = delete;

  /** @return Scene whose callbacks remain valid while this stationary demo is alive. */
  ui::Scene &scene() noexcept {
    return scene_;
  }

private:
  // Keep the longest requested wait at 31 ms; the observed host coalesces longer waits.
  static constexpr ProgressAnimationOptions ANIMATION_OPTIONS{std::chrono::milliseconds{6000}, 33, 60};
  static constexpr SchedulerTime INITIAL_CADENCE_MS = 31;
  static constexpr SchedulerTime COMPLETION_MS = 12000;

  ui::Description<Column> content() {
    FrameOptions frame;

    frame.pattern = FramePattern::ROUNDED;
    frame.title = " Perimeter progress ";
    frame.titleDecoration = TitleDecoration::SQUARE;
    frame.progress = state_;
    frame.progressStyle = CellStyle{RgbColor{20, 140, 170}, {}, true};

    return ui::vbox(
             ui::label("Clockwise progress"),
             ui::label(status_, "Progress: 0%"),
             ui::label(""),
             ui::label("Title and content stay put."),
             ui::label("Try resizing this terminal."),
             ui::spacer(),
             ui::button("Pause / resume", [this] {
               pause();
             }),
             ui::label("Space pause | F2 theme"), ui::label("F5 known | F6 unknown"), ui::label("F7 fail | F8 cancel"), ui::label("F10 quit"))
      .framed(border_, frame)
      .flex();
  }

  void publish() {
    example::take(setBorderProgress(app_->tree(), border_.node(), state_));

    const auto mode = state_.mode == ProgressMode::SUCCEEDED ? "Complete"
      : state_.mode == ProgressMode::FAILED                  ? "Failed"
      : state_.mode == ProgressMode::CANCELLED               ? "Cancelled"
      : state_.mode == ProgressMode::INDETERMINATE           ? "Working"
                                                             : "Progress";

    const auto suffix = paused_ ? " (paused)" : "";

    status_.text() = state_.mode == ProgressMode::INDETERMINATE
      ? std::format("{}{}", mode, suffix)
      : std::format("{}: {}%{}", mode, static_cast<int>(state_.value * 100), suffix);
  }

  std::uint64_t currentPathCells() {
    const auto geometry = border_.geometry();

    if (!geometry) {
      const auto treeError = std::get_if<TreeError>(&geometry.error().cause);

      if (treeError && *treeError == TreeError::INVALID_GEOMETRY) {
        return 0;
      }

      example::take(geometry);
    }

    return progressPerimeterCells(geometry->local.size());
  }

  void schedule() {
    const auto cells = currentPathCells();
    const auto interval = progressAnimationInterval(cells, ANIMATION_OPTIONS);
    const auto delay = interval ? static_cast<SchedulerTime>(interval->count()) : INITIAL_CADENCE_MS;

    timer_ = example::take(app_->scheduler().at(scope_, app_->now() + delay, [this] {
      elapsed_ += app_->now() - last_;
      last_ = app_->now();

      if (state_.mode == ProgressMode::DETERMINATE) {
        state_.value = std::min(1., static_cast<double>(elapsed_) / static_cast<double>(COMPLETION_MS));

        if (state_.value == 1) {
          state_.mode = ProgressMode::SUCCEEDED;
        }
      } else {
        const auto next = advanceProgressPhase(state_.phase, currentPathCells());

        if (next) {
          state_.phase = *next;
        }
      }

      publish();

      if (state_.mode == ProgressMode::DETERMINATE || state_.mode == ProgressMode::INDETERMINATE) {
        schedule();
      }
    }));
  }

  void pause() {
    if (state_.mode != ProgressMode::DETERMINATE && state_.mode != ProgressMode::INDETERMINATE) {
      return;
    }

    paused_ = !paused_;
    timer_ = {};
    last_ = app_->now();
    publish();

    if (!paused_) {
      schedule();
    }
  }

  void restart(ProgressMode mode) {
    timer_ = {};
    state_ = {mode};
    elapsed_ = 0;
    paused_ = false;
    last_ = app_->now();
    publish();
    schedule();
  }

  void finish(ProgressMode mode) {
    timer_ = {};
    state_.mode = mode;
    paused_ = false;
    publish();
  }

  bool light_{}, paused_{};
  Application *app_{};
  ManagedScene *owner_{};
  ui::Ref<Border> border_;
  ui::Ref<Label> status_;
  ProgressState state_{ProgressMode::DETERMINATE};
  SchedulerTime elapsed_{}, last_{};
  UiScope scope_;
  Subscription timer_, timeout_;
  ui::Scene scene_;
};
} // namespace

/** @brief Parse help without opening a terminal; run only after successful validation. */
int main(int argc, char **argv) {
  bool help{};
  bool check{};
  std::string theme = "dark";
  int seconds{};
  auto cli = lyra::cli()
    | lyra::opt(check)["--check"]("Prepare bindings and close without opening a terminal")
    | lyra::opt(theme, "theme")["--theme"]("dark (default) or light").choices("dark", "light")
    | lyra::opt(seconds, "seconds")["--seconds"]("Automatic exit after 1..3600 seconds; default 0 waits")
    | lyra::help(help).description("Perimeter progress: native C++ frame animation. No files or network. "
                                   "F2 theme, Space pause, F5 known, F6 unknown, F7 fail, F8 cancel, F10 quit. "
                                   "Exit 0 success/help, 1 runtime failure, 2 invalid arguments.");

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
    ProgressDemo demo(theme == "light", seconds);

    const auto result = check
      ? demo.scene().prepareChecked().and_then([&] {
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
