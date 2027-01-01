// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include "../gallery/common.hpp"
#include <portals/shortcut.hpp>
#include <portals/ui_lyra.hpp>
#include <portals/ui_progress_effect.hpp>
#include <portals/ui_style.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <iostream>

#ifdef _WIN32
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#else
#  include <unistd.h>
#endif

namespace {
using namespace portals;

NativeTerminalHandles nativeHandles() noexcept {
#ifdef _WIN32
  return {reinterpret_cast<std::intptr_t>(GetStdHandle(STD_INPUT_HANDLE)),
          reinterpret_cast<std::intptr_t>(GetStdHandle(STD_OUTPUT_HANDLE))};
#else
  return {STDIN_FILENO, STDOUT_FILENO};
#endif
}

// Decorate the existing managed session only to prepare custom views from its final layout snapshot.
class ProgressEffectGallery final : public ApplicationScene {
public:
  /** @brief Own a native progress-effect demonstration and its callback lifetimes.
   * @param light Select the light palette instead of the dark palette.
   * @param ascii Use portable ASCII glyphs instead of box drawing.
   * @param mode Initial effect index in the stable name list.
   * @param seconds Automatic exit delay; zero disables the deadline.
   * @param progress Fixed fraction, or a negative value for automatic progress.
   * @param reduced Disable animated reference ticks.
   */
  ProgressEffectGallery(bool light, bool ascii, int mode, int seconds, double progress, bool reduced)
      : light_(light), reduced_(reduced), mode_(mode), fixedProgress_(progress),
        app_(example::take(Application::create())), owner_(example::take(ManagedScene::create(*app_))) {
    ProgressEffectOptions options;

    options.widthPolicy = app_->widthPolicy();
    options.glyphs = ascii ? PrimitiveGlyphs::ASCII : PrimitiveGlyphs::UNICODE_GLYPHS;
    options.preferredHeight = 2;

    FrameOptions frame;

    frame.pattern = FramePattern::ROUNDED;
    frame.title = " Progress effects ";
    frame.titleDecoration = TitleDecoration::SQUARE;

    const auto body = example::take(
      ui::mount(*owner_, ui::vbox(ui::label(caption_, "Progress effect"), ui::label(motionCaption_, "Running"), ui::label("").flex(), ui::progressEffect(surface_, options).height(2), ui::label("").flex(), ui::label("F2 theme | F3/F4 effect"), ui::label("F5 state | F6 restart"), ui::label("Space pause | F10 quit")).framed(frame).flex()));
    // Framed sizing addresses the outer Border; the inner column also needs a viewport policy.
    example::take(setSizePolicy(app_->tree(), body, DEFAULT_VIEWPORT_POLICY));
    example::take(owner_->theme(light_ ? catppuccinLatteTheme() : nordTheme()));

    scope_ = example::take(app_->scheduler().makeScope());
    last_ = app_->now();
    updateCaption();
    if (!(fixedProgress_ >= 0 && reduced_))
      schedule();

    example::take(owner_->onKey(example::take(parseShortcut("F2")), [this] {
      light_ = !light_;
      example::take(owner_->theme(light_ ? catppuccinLatteTheme() : nordTheme()));
    }));
    example::take(owner_->onKey(example::take(parseShortcut("F3")), [this] {
      changeMode(-1);
    }));
    example::take(owner_->onKey(example::take(parseShortcut("F4")), [this] {
      changeMode(1);
    }));
    example::take(owner_->onKey(example::take(parseShortcut("F5")), [this] {
      statusIndex_ = (statusIndex_ + 1) % STATES.size();
      timer_ = {};

      if (statusIndex_ == 0) {
        elapsed_ = 0;
        frame_ = 0;
      }

      last_ = app_->now();
      updateCaption();
      example::take(app_->tree().invalidate(surface_.node(), Invalidation::PAINT));
      schedule();
    }));
    example::take(owner_->onKey(example::take(parseShortcut("F6")), [this] {
      restart();
    }));
    example::take(owner_->onKey(Shortcut{key::Chord{InputKey::CHARACTER, U' '}}, [this] {
      paused_ = !paused_;
      timer_ = {};
      last_ = app_->now();
      updateCaption();

      if (!paused_ && !(fixedProgress_ >= 0 && reduced_)) {
        schedule();
      }
    }));
    example::take(owner_->onKey(example::take(parseShortcut("F10 | Ctrl+C")), [this] {
      app_->requestStop();
    }));

    if (seconds > 0) {
      timeout_ =
        example::take(app_->scheduler().at(scope_, app_->now() + static_cast<SchedulerTime>(seconds) * 1000, [this] {
          app_->requestStop();
        }));
    }
  }

  ProgressEffectGallery(const ProgressEffectGallery &) = delete;
  ProgressEffectGallery &operator=(const ProgressEffectGallery &) = delete;

  /** @brief Check final viewport preparation, visible painting and theme inheritance without terminal I/O. */
  void check() {
    for (const auto size : {CellSize{80, 25}, CellSize{32, 18}}) {
      fixedProgress_ = .55;
      for (mode_ = 0; mode_ < static_cast<int>(PROGRESS_EFFECT_NAMES.size()); ++mode_) {
        example::take(prepare(*app_, size));

        std::optional<LayoutSnapshot> snapshot;
        const auto bounds = example::take(CellRect::from({}, size));

        example::take(app_->tree().frame([&] {
          example::take(layoutTree(app_->tree(), app_->root(), bounds, bounds));
          snapshot.emplace(example::take(LayoutSnapshot::capture(app_->tree(), app_->root())));
        }));
        example::take(prepareViews(*app_, *snapshot));

        const auto surfaceSize = example::take(snapshot->viewport(surface_.node()));

        if (surfaceSize.width <= 0 || surfaceSize.height <= 0) {
          throw std::runtime_error("effect viewport unexpectedly collapsed");
        }

        struct Sink final : PaintContext {
          std::vector<RenderCommand> commands = std::vector<RenderCommand>(std::initializer_list<RenderCommand>{});

          /** @copydoc ApplicationScene::submit */
          std::expected<void, TreeError> submit(std::span<const RenderCommand> values) override {
            for (const auto &value : values) {
              commands.push_back(value);
            }
            return {};
          }
        } sink;

        bool visibleInk = false;

        example::take(app_->tree().frame([&] {
          example::take(layoutTree(app_->tree(), app_->root(), bounds, bounds));
          example::take(app_->tree().paint(surface_.node(), sink));
          const auto rendered = example::take(renderFullFrame(surfaceSize, sink.commands, app_->widthPolicy()));
          std::optional<RgbColor> expectedBackground;

          example::take(app_->tree().read(caption_.node(), [&](const Label &label) {
            expectedBackground = label.computedStyle()->normal.background;
          }));

          for (int y = 0; y < surfaceSize.height; ++y) {
            for (int x = 0; x < surfaceSize.width; ++x) {
              const auto cell = example::take(rendered.at({x, y}));
              visibleInk = visibleInk || (cell.glyph != " " && cell.glyph != "⠀");
              if (cell.style.background != expectedBackground) {
                throw std::runtime_error("effect background differs from the active theme");
              }
            }
          }
        }));

        if (!visibleInk) {
          throw std::runtime_error("effect preparation produced no visible artwork");
        }
      }
    }

    stop(*app_);
  }

  /** @brief Run the owned native terminal session until quit or its configured deadline. */
  void run() {
    auto terminal = example::take(openNativeApplicationTerminal(nativeHandles()));

    // Preserve the managed error collector and the same terminal restoration path.
    example::take(owner_->run(*this, *terminal));
  }

  /** @copydoc ApplicationScene::prepare */
  std::expected<void, TreeError> prepare(Application &app, CellSize size) override {
    return owner_->prepare(app, size);
  }

  /** @copydoc ApplicationScene::input */
  std::expected<bool, TreeError> input(Application &app, const InputEvent &event) override {
    return owner_->input(app, event);
  }

  /** @copydoc ApplicationScene::usesPreparedLayout */
  bool usesPreparedLayout() const noexcept override {
    return true;
  }

  /** @copydoc ApplicationScene::usesGeometrySnapshot */
  bool usesGeometrySnapshot() const noexcept override {
    return owner_->usesGeometrySnapshot();
  }

  /** @copydoc ApplicationScene::requiresHoverMotion */
  bool requiresHoverMotion() const noexcept override {
    return owner_->requiresHoverMotion();
  }

  /** @copydoc ApplicationScene::requiresPointerMotion */
  bool requiresPointerMotion() const noexcept override {
    return owner_->requiresPointerMotion();
  }

  /** @copydoc ApplicationScene::requiresBackgroundExecutor */
  bool requiresBackgroundExecutor() const noexcept override {
    return owner_->requiresBackgroundExecutor();
  }

  /** @copydoc ApplicationScene::prepareViews */
  std::expected<void, TreeError> prepareViews(Application &app, const LayoutSnapshot &snapshot) override {
    const auto prepared = owner_->prepareViews(app, snapshot);

    if (!prepared) {
      return prepared;
    }

    const auto size = snapshot.viewport(surface_.node());

    if (!size) {
      return std::unexpected(size.error());
    }

    ProgressEffectState state;
    state.progress.value = fixedProgress_ >= 0 ? fixedProgress_ : std::min(1.0, static_cast<double>(elapsed_) / LOAD_MS);
    state.completion =
      fixedProgress_ >= 0 ? 0 : (elapsed_ > LOAD_MS ? static_cast<double>(elapsed_ - LOAD_MS) / SETTLE_MS : 0.0);
    state.progress.mode = STATES[statusIndex_];
    if (state.progress.mode == ProgressMode::SUCCEEDED)
      state.completion = 1;
    state.frame = frame_;
    state.reducedMotion = reduced_;
    return prepareProgressEffect(app.tree(), surface_.node(), static_cast<ProgressEffectPreset>(mode_), state, *size);
  }

  /** @copydoc ApplicationScene::completedLayout */
  std::expected<void, TreeError> completedLayout(Application &app) override {
    return owner_->completedLayout(app);
  }

  /** @copydoc ApplicationScene::afterDispatch */
  std::expected<void, TreeError> afterDispatch(Application &app) override {
    return owner_->afterDispatch(app);
  }

  /** @copydoc ApplicationScene::hasPendingLayout */
  bool hasPendingLayout() const noexcept override {
    return owner_->hasPendingLayout();
  }

  /** @copydoc ApplicationScene::stop */
  void stop(Application &app) override {
    timer_ = {};
    timeout_ = {};
    static_cast<void>(scope_.close());
    owner_->stop(app);
  }

private:
  static constexpr std::array<ProgressMode, 4> STATES{ProgressMode::DETERMINATE, ProgressMode::SUCCEEDED, ProgressMode::FAILED, ProgressMode::CANCELLED};
  static constexpr std::array<std::string_view, 4> STATE_NAMES{"Running", "Succeeded", "Failed", "Cancelled"};
  static constexpr std::size_t SUCCEEDED_STATE = 1;
  static constexpr SchedulerTime CADENCE_MS = 33;
  static constexpr SchedulerTime LOAD_MS = 9000;
  static constexpr SchedulerTime SETTLE_MS = 1500;
  static constexpr SchedulerTime CYCLE_MS = LOAD_MS + SETTLE_MS;

  void changeMode(int step) {
    const auto count = static_cast<int>(PROGRESS_EFFECT_NAMES.size());

    mode_ = (mode_ + step + count) % count;
    restart();
  }

  void restart() {
    timer_ = {};
    elapsed_ = 0;
    frame_ = 0;
    statusIndex_ = 0;
    paused_ = false;
    last_ = app_->now();
    updateCaption();
    example::take(app_->tree().invalidate(surface_.node(), Invalidation::PAINT));
    schedule();
  }

  void updateCaption() {
    auto name = example::text(PROGRESS_EFFECT_NAMES[mode_], app_->widthPolicy());
    example::take(setControlText(app_->tree(), caption_.node(), std::move(name)));
    auto state = example::text(std::format("{}{}", STATE_NAMES[statusIndex_], paused_ ? " | paused" : reduced_ ? " | reduced"
                                                                                                               : ""),
                               app_->widthPolicy());
    example::take(setControlText(app_->tree(), motionCaption_.node(), std::move(state)));
  }

  void schedule() {
    if (paused_ || (fixedProgress_ >= 0 && reduced_) || statusIndex_ != 0)
      return;
    timer_ = example::take(app_->scheduler().at(scope_, app_->now() + CADENCE_MS, [this] {
      const auto now = app_->now();

      if (fixedProgress_ < 0) {
        // Preserve the full completion interval at progress one before entering the terminal state.
        elapsed_ += std::min(now - last_, CYCLE_MS - elapsed_);

        if (elapsed_ == CYCLE_MS) {
          statusIndex_ = SUCCEEDED_STATE;
          updateCaption();
        }
      }

      last_ = now;
      ++frame_;
      example::take(app_->tree().invalidate(surface_.node(), Invalidation::PAINT));
      schedule();
    }));
  }

  bool light_{}, paused_{}, reduced_{};
  int mode_{};
  std::size_t statusIndex_{};
  double fixedProgress_{-1};
  std::uint32_t frame_{};
  std::unique_ptr<Application> app_;
  std::unique_ptr<ManagedScene> owner_;
  ui::Ref<ProgressEffect> surface_;
  ui::Ref<Label> caption_;
  ui::Ref<Label> motionCaption_;
  UiScope scope_;
  Subscription timer_, timeout_;
  SchedulerTime last_{}, elapsed_{};
};
} // namespace

/** @brief CLI help/validation complete before creating application services or opening a terminal. */
int main(int argc, char **argv) {
  bool help{}, check{}, ascii{}, reduced{};
  std::string progressText;
  double progress = -1;
  int mode{}, seconds{};
  std::string theme = "dark";
  auto cli = lyra::cli() | lyra::opt(check)["--check"]("Prepare all 50 effects at 80x25 and 32x18 without opening a terminal") | lyra::opt(theme, "theme")["--theme"]("dark (default) or light").choices("dark", "light") | lyra::opt(mode, "mode")["--mode"]("Initial effect: 0..49 (default 0)") | lyra::opt(progressText, "fraction")["--progress"]("Fixed finite fraction 0..1; default 9s fill then 1.5s completion and hold") | lyra::opt(reduced)["--reduced-motion"]("Use stationary frame zero") | lyra::opt(ascii)["--ascii"]("Use portable ASCII brushes") | lyra::opt(seconds, "seconds")["--seconds"]("Exit after 1..3600 seconds; default 0 waits") | lyra::help(help).description("Progress effects: 50 deterministic native progress effects. "
                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                 "No files or network. F2 theme, F3/F4 effect (restarts), F5 state, F6 restart, Space pause, F10 quit. "
                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                 "Exit 0 success/help, 1 runtime failure, 2 invalid arguments.");

  const auto parsed = cli.parse({argc, argv});

  if (!parsed || mode < 0 || mode >= static_cast<int>(PROGRESS_EFFECT_NAMES.size()) || seconds < 0 || seconds > 3600) {
    std::cerr << "Invalid arguments\n"
              << cli;
    return 2;
  }

  if (help) {
    std::cout << cli;
    return 0;
  }

  const bool hasProgress = std::any_of(argv + 1, argv + argc, [](const char *arg) {
    const std::string_view value(arg);
    return value == "--progress" || value.starts_with("--progress=");
  });

  if (hasProgress) {
    try {
      std::size_t consumed = 0;
      progress = std::stod(progressText, &consumed);
      if (consumed != progressText.size() || !std::isfinite(progress) || progress < 0 || progress > 1) {
        std::cerr << "Invalid progress fraction\n";
        return 2;
      }
    } catch (const std::exception &) {
      std::cerr << "Invalid progress fraction\n";
      return 2;
    }
  }
  try {
    ProgressEffectGallery demo(theme == "light", ascii, mode, seconds, progress, reduced);

    if (check) {
      demo.check();
    } else {
      demo.run();
    }

    return 0;
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
