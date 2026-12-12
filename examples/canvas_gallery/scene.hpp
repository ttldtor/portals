// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#pragma once

#include <portals/application.hpp>
#include <portals/canvas.hpp>
#include <portals/ui.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>

namespace canvas_gallery {
using namespace portals;

template <class T, class E>
T require(std::expected<T, E> result, const char *operation) {
  if (!result) {
    throw std::runtime_error(operation);
  }

  if constexpr (!std::is_void_v<T>) {
    return std::move(*result);
  }
}

// The brush and the context are borrowed only for this synchronous paint.
class CellDrawing final : public SizedWidget {
public:
  CellDrawing() : brush_(require(GraphemeText::from("*"), "create cell brush")) {
  }

  std::expected<CellSize, TreeError> measure(CellSize available) override {
    return available;
  }

  std::expected<void, TreeError> arrange(CellRect area) override {
    size_ = area.size();
    return {};
  }

  std::expected<void, TreeError> paint(PaintContext &context) override {
    auto bounds = CellRect::from({}, size_);

    if (!bounds) {
      return std::unexpected(TreeError::INVALID_GEOMETRY);
    }

    if (size_.width <= 0 || size_.height <= 0) {
      return {};
    }

    Canvas canvas(context, *bounds, &brush_);
    const auto style = computedStyle() ? computedStyle()->normal : CellStyle{};

    if (auto line = canvas.line({0, size_.height - 1}, {size_.width - 1, 0}, style); !line) {
      return line;
    }

    return canvas.point({size_.width / 2, size_.height / 2}, style);
  }

private:
  CellSize size_{};
  GraphemeText brush_;
};

/** A single UI-thread scene. The app and resources outlive this object.
 * Stop and join the source after Application::run has restored the terminal.
 * UI callbacks retain their own control state through scene retirement.
 */
class GalleryScene {
  struct Controls {
    Application *app{};
    bool graphics{};
    bool imagesVisible{true};
    ui::Ref<CanvasView> still;
    ui::Ref<CanvasView> moving;
    ui::Ref<Dialog> dialog;
    std::atomic<bool> paused{};
  };

public:
  GalleryScene(Application &app, ManagedScene &scene, const RasterContext &resources, bool graphics)
      : app_(app), scene_(scene), resources_(resources), controls_(std::make_shared<Controls>()) {
    controls_->app = &app;
    controls_->graphics = graphics;

    require(scene_.theme(modernTheme()), "install gallery theme");

    if (graphics) {
      auto still = require(resources_.makeFrameStream(), "create still image stream");
      auto moving = require(resources_.makeFrameStream(), "create animation stream");
      auto image = require(makeImage(0, false), "create still image");

      mountGraphics(std::move(still.consumer), std::move(moving.consumer));
      require(still.producer.publish(image), "publish still image");
      require(still.producer.finish(), "finish still image");
      source_.emplace(std::move(moving.producer));
    } else {
      mountText();
    }

    require(scene_.onInput([app = &app](const InputEvent &event) -> std::expected<bool, ManagedError> {
      if (const auto *key = std::get_if<KeyEvent>(&event);
          key && key->action != KeyAction::RELEASE && key->key == InputKey::F10) {
        app->requestStop();
        return true;
      }

      return false;
    }),
            "bind F10");
  }

  GalleryScene(const GalleryScene &) = delete;
  GalleryScene &operator=(const GalleryScene &) = delete;

  ~GalleryScene() {
    stopSource();
  }

  void startSource() {
    if (!source_ || worker_.joinable()) {
      return;
    }

    worker_ = std::jthread([this, producer = std::move(*source_)](std::stop_token stop) mutable {
      using namespace std::chrono_literals;
      constexpr auto INTERVAL = 1000ms / 30;
      std::uint32_t frame = 0;

      while (!stop.stop_requested()) {
        if (!controls_->paused.load(std::memory_order_relaxed)) {
          auto image = makeImage(frame++, true);

          if (!image) {
            sourceFailed_.store(true, std::memory_order_relaxed);
            (void)producer.fail(image.error());
            return;
          }

          auto result = producer.publish(*image);

          if (!result) {
            if (result.error().kind != RasterErrorKind::CLOSED && !stop.stop_requested()) {
              sourceFailed_.store(true, std::memory_order_relaxed);
              (void)producer.fail(result.error());
            }
            return;
          }
        }

        std::this_thread::sleep_for(INTERVAL);
      }

      (void)producer.cancel();
    });
    source_.reset();
  }

  void stopSource() noexcept {
    if (worker_.joinable()) {
      worker_.request_stop();
      worker_.join();
    }
  }

  [[nodiscard]] bool sourceFailed() const noexcept {
    return sourceFailed_.load(std::memory_order_relaxed);
  }

  std::expected<void, ManagedError> setImagesVisible(bool visible) {
    return setVisible(controls_, visible);
  }

  void pause(bool value) noexcept {
    controls_->paused.store(value, std::memory_order_relaxed);
  }

  std::expected<void, ManagedError> showDialog() {
    return controls_->dialog.open().result();
  }

  std::expected<void, ManagedError> closeDialog() {
    return controls_->dialog.dismiss().result();
  }

private:
  static std::expected<void, ManagedError> setVisible(const std::shared_ptr<Controls> &controls, bool visible) {
    if (!controls->graphics) {
      return {};
    }

    for (const auto node : {controls->still.node(), controls->moving.node()}) {
      if (auto result = controls->app->tree().setVisible(node, visible); !result) {
        return std::unexpected(ManagedError{ManagedPhase::INPUT, node.id(), result.error(), {}, {}});
      }
    }

    controls->imagesVisible = visible;
    return {};
  }

  std::expected<RasterImage, RasterError> makeImage(std::uint32_t frame, bool animated) const {
    constexpr std::int32_t WIDTH = 160;
    constexpr std::int32_t HEIGHT = 90;
    auto buffer = resources_.makeBuffer({WIDTH, HEIGHT});

    if (!buffer) {
      return std::unexpected(buffer.error());
    }

    auto pixels = buffer->pixels();

    for (std::int32_t y = 0; y < HEIGHT; ++y) {
      for (std::int32_t x = 0; x < WIDTH; ++x) {
        const auto index = (static_cast<std::size_t>(y) * WIDTH + x) * 3;
        const auto shift = animated ? frame % 160 : 0;

        pixels[index] = static_cast<std::uint8_t>((x + shift) % 160 * 255 / 159);
        pixels[index + 1] = static_cast<std::uint8_t>(y * 255 / (HEIGHT - 1));
        pixels[index + 2] = animated ? 180 : static_cast<std::uint8_t>((x + y) % 256);
      }
    }

    return std::move(*buffer).seal();
  }

  template <class Body>
  void mount(Body body) {
    const auto controls = controls_;

    // clang-format off
    require(ui::mount(scene_, ui::overlayHost(
      ui::vbox(
        ui::label("Canvas gallery | Tab / Shift+Tab | F10 quit"),
        ui::hbox(
          ui::button("Images", [controls] { return setVisible(controls, !controls->imagesVisible); }).visible(controls->graphics),
          ui::button("Pause", [controls] { controls->paused.store(!controls->paused.load(std::memory_order_relaxed), std::memory_order_relaxed); }).visible(controls->graphics),
          ui::button("Dialog", [controls] { return controls->dialog.open().result(); }),
          ui::button("Quit", [controls] { controls->app->requestStop(); })),
        ui::label("Cell Canvas: point and line"),
        ui::custom<CellDrawing>().height(4),
        std::move(body).flexY()),
      ui::dialog(controls->dialog, "Modal over graphics", ui::vbox(
        ui::label("Close to restore the underlying scene."),
        ui::button("Close", [controls] { return controls->dialog.dismiss().result(); })).width(38),
        {.mode = DialogMode::MODAL, .maximumPanelSize = {40, 6}}))), "mount gallery");
    // clang-format on
  }

  void mountGraphics(FrameConsumer still, FrameConsumer moving) {
    CanvasViewOptions animation;

    animation.onFinished = [app = &app_](FramePresentationOutcome outcome) {
      if (outcome.status == FramePresentationStatus::FAILED) {
        app->requestStop();
      }
    };

    // Each view consumes its own stream directly; delivery remains owned by Portals.
    mount(ui::hbox(
      ui::vbox(ui::label("Static RGB"), ui::canvasView(controls_->still, std::move(still)).flexY()).flexX(),
      ui::vbox(ui::label("Animated RGB"), ui::canvasView(controls_->moving, std::move(moving), std::move(animation)).flexY()).flexX()));
  }

  void mountText() {
    mount(ui::vbox(ui::label("Raster graphics unavailable; cell Canvas remains active.")));
  }

  Application &app_;
  ManagedScene &scene_;
  const RasterContext &resources_;
  std::shared_ptr<Controls> controls_;
  std::optional<FrameProducer> source_;
  std::atomic<bool> sourceFailed_{};
  std::jthread worker_;
};
} // namespace canvas_gallery
