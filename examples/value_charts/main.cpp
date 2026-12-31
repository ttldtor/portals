// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include "../gallery/common.hpp"
#include <portals/shortcut.hpp>
#include <portals/ui_chart_surfaces.hpp>
#include <portals/ui_lyra.hpp>
#include <portals/ui_style.hpp>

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
class ValueGallery final : public ApplicationScene {
public:
  /** @brief Own a native three-form chart demonstration and its callback lifetimes.
   * @param light Select the light palette instead of the dark palette.
   * @param ascii Use portable ASCII glyphs instead of box drawing.
   * @param mode Initial chart: zero heat map, one horizontal bars, two ring.
   * @param seconds Automatic exit delay; zero disables the deadline.
   */
  ValueGallery(bool light, bool ascii, int mode, int seconds)
      : light_(light), mode_(mode), app_(example::take(Application::create())),
        owner_(example::take(ManagedScene::create(*app_))) {
    ChartSurfaceOptions options;

    options.widthPolicy = app_->widthPolicy();
    options.glyphSet = ascii ? ChartGlyphSet::ASCII : ChartGlyphSet::BOX_DRAWING;

    FrameOptions frame;

    frame.pattern = FramePattern::ROUNDED;
    frame.title = " Value charts ";
    frame.titleDecoration = TitleDecoration::SQUARE;

    const auto body = example::take(ui::mount(
      *owner_, ui::vbox(ui::label(caption_, "Heat map"), ui::chartSurface(surface_, options).flex(), ui::label("F2 theme | F3/F4 chart"), ui::label("Space pause | F10 quit")).framed(frame).flex()));
    // Framed sizing addresses the outer Border; the inner column also needs a viewport policy.
    example::take(setSizePolicy(app_->tree(), body, DEFAULT_VIEWPORT_POLICY));
    example::take(owner_->theme(light_ ? catppuccinLatteTheme() : nordTheme()));

    for (std::size_t y = 0; y < HEAT_SIDE; ++y) {
      for (std::size_t x = 0; x < HEAT_SIDE; ++x) {
        heat_[y * HEAT_SIDE + x] = std::sin(static_cast<double>(x) * .17) + std::cos(static_cast<double>(y) * .13);
      }
    }

    scope_ = example::take(app_->scheduler().makeScope());
    last_ = app_->now();
    updateCaption();
    schedule();

    example::take(owner_->onKey(example::take(parseShortcut("F2")), [this] {
      light_ = !light_;
      example::take(owner_->theme(light_ ? catppuccinLatteTheme() : nordTheme()));
    }));
    example::take(owner_->onKey(example::take(parseShortcut("F3")), [this] {
      changeMode(2);
    }));
    example::take(owner_->onKey(example::take(parseShortcut("F4")), [this] {
      changeMode(1);
    }));
    example::take(owner_->onKey(Shortcut{key::Chord{InputKey::CHARACTER, U' '}}, [this] {
      paused_ = !paused_;
      timer_ = {};
      last_ = app_->now();
      updateCaption();

      if (!paused_) {
        schedule();
      }
    }));
    example::take(owner_->onKey(example::take(parseShortcut("F10 | Ctrl+C")), [this] {
      app_->requestStop();
    }));

    if (seconds > 0) {
      timeout_ = example::take(app_->scheduler().at(scope_, app_->now() + static_cast<SchedulerTime>(seconds) * 1000,
                                                    [this] {
                                                      app_->requestStop();
                                                    }));
    }
  }

  ValueGallery(const ValueGallery &) = delete;
  ValueGallery &operator=(const ValueGallery &) = delete;

  /** @brief Check final viewport preparation, visible painting and theme inheritance without terminal I/O. */
  void check() {
    for (const auto size : {CellSize{80, 25}, CellSize{32, 18}}) {
      for (mode_ = 0; mode_ < 3; ++mode_) {
        example::take(prepare(*app_, size));

        std::optional<LayoutSnapshot> snapshot;
        const auto bounds = example::take(CellRect::from({}, size));

        example::take(app_->tree().frame([&] {
          example::take(layoutTree(app_->tree(), app_->root(), bounds, bounds));
          snapshot.emplace(example::take(LayoutSnapshot::capture(app_->tree(), app_->root())));
        }));
        example::take(prepareViews(*app_, *snapshot));

        const auto chartSize = example::take(snapshot->viewport(surface_.node()));

        if (chartSize.width == 0 || chartSize.height == 0) {
          throw std::runtime_error("chart viewport unexpectedly collapsed");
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

        example::take(app_->tree().frame([&] {
          example::take(layoutTree(app_->tree(), app_->root(), bounds, bounds));
          example::take(app_->tree().paint(surface_.node(), sink));
          const auto rendered = example::take(renderFullFrame(chartSize, sink.commands, app_->widthPolicy()));
          std::optional<RgbColor> expectedBackground;

          example::take(app_->tree().read(caption_.node(), [&](const Label &label) {
            expectedBackground = label.computedStyle()->normal.background;
          }));

          for (int y = 0; y < chartSize.height; ++y) {
            for (int x = 0; x < chartSize.width; ++x) {
              if (example::take(rendered.at({x, y})).style.background != expectedBackground) {
                throw std::runtime_error("chart background differs from the active theme");
              }
            }
          }
        }));

        if (sink.commands.size() <= 1) {
          throw std::runtime_error("chart preparation produced no visible data commands");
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

    if (mode_ == 0) {
      const auto first = static_cast<std::size_t>((elapsed_ / 100) % HEAT_SIDE);

      return prepareHeatMap(app.tree(), surface_.node(), {heat_, HEAT_SIDE, HEAT_SIDE}, *size, first);
    }

    if (mode_ == 1) {
      const auto phase = static_cast<double>(elapsed_) / 1000;
      const std::array<ChartBar, 5> values{{{"Alpha", 3 * std::sin(phase)}, {"Long visible name", 2 * std::cos(phase)}, {"Negative", -2}, {"Zero", 0}, {"Final", 1.5}}};

      return prepareHorizontalBars(app.tree(), surface_.node(), values, *size);
    }

    return prepareProgressRing(app.tree(), surface_.node(), static_cast<double>(elapsed_ % 6000) / 6000, *size);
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
  static constexpr std::size_t HEAT_SIDE = 100;
  static constexpr SchedulerTime CADENCE_MS = 40;

  void changeMode(int step) {
    mode_ = (mode_ + step) % 3;
    updateCaption();
    example::take(app_->tree().invalidate(surface_.node(), Invalidation::PAINT));
  }

  void updateCaption() {
    static constexpr std::array<std::string_view, 3> NAMES{"Heat map", "Horizontal bars", "Progress ring"};

    auto text = example::text(std::format("{}{}", NAMES[mode_], paused_ ? " (paused)" : ""), app_->widthPolicy());

    example::take(setControlText(app_->tree(), caption_.node(), std::move(text)));
  }

  void schedule() {
    timer_ = example::take(app_->scheduler().at(scope_, app_->now() + CADENCE_MS, [this] {
      const auto now = app_->now();
      const auto previousHeatRow = elapsed_ / 100;

      elapsed_ += now - last_;
      last_ = now;

      if (mode_ != 0 || elapsed_ / 100 != previousHeatRow) {
        example::take(app_->tree().invalidate(surface_.node(), Invalidation::PAINT));
      }

      schedule();
    }));
  }

  bool light_{}, paused_{};
  int mode_{};
  std::unique_ptr<Application> app_;
  std::unique_ptr<ManagedScene> owner_;
  ui::Ref<ChartSurface> surface_;
  ui::Ref<Label> caption_;
  std::array<double, HEAT_SIDE * HEAT_SIDE> heat_{};
  UiScope scope_;
  Subscription timer_, timeout_;
  SchedulerTime last_{}, elapsed_{1500};
};
} // namespace

/** @brief CLI help/validation complete before creating application services or opening a terminal. */
int main(int argc, char **argv) {
  bool help{}, check{}, ascii{};
  int mode{}, seconds{};
  std::string theme = "dark";
  auto cli = lyra::cli()
    | lyra::opt(check)["--check"]("Prepare all three forms at 80x25 and 32x18 without opening a terminal")
    | lyra::opt(theme, "theme")["--theme"]("dark (default) or light").choices("dark", "light")
    | lyra::opt(mode, "mode")["--mode"]("Initial form: 0 heat (default), 1 bars, 2 ring")
    | lyra::opt(ascii)["--ascii"]("Use portable ASCII brushes")
    | lyra::opt(seconds, "seconds")["--seconds"]("Exit after 1..3600 seconds; default 0 waits")
    | lyra::help(help).description("Value charts: bounded native heat map, horizontal bars and progress ring. "
                                   "No files or network. F2 theme, F3/F4 chart, Space pause, F10 quit. "
                                   "Exit 0 success/help, 1 runtime failure, 2 invalid arguments.");

  const auto parsed = cli.parse({argc, argv});

  if (!parsed || mode < 0 || mode > 2 || seconds < 0 || seconds > 3600) {
    std::cerr << "Invalid arguments\n"
              << cli;
    return 2;
  }

  if (help) {
    std::cout << cli;
    return 0;
  }

  try {
    ValueGallery demo(theme == "light", ascii, mode, seconds);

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
