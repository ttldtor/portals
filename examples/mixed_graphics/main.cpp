// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/application.hpp>
#include <portals/canvas.hpp>
#include <portals/sixel.hpp>

#include <lyra/lyra.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <format>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#ifdef _WIN32
#  define NOMINMAX
#  include <windows.h>
#endif

namespace {
using namespace portals;
using namespace std::chrono_literals;

template <class T, class E>
T require(std::expected<T, E> result, std::string_view operation) {
  if (!result) {
    if constexpr (requires { result.error().kind; }) {
      throw std::runtime_error(std::format("{} (error {})", operation, static_cast<int>(result.error().kind)));
    } else if constexpr (std::is_enum_v<E>) {
      throw std::runtime_error(std::format("{} (error {})", operation, static_cast<int>(result.error())));
    } else {
      throw std::runtime_error(std::string(operation));
    }
  }

  if constexpr (!std::is_void_v<T>) {
    return std::move(*result);
  }
}

RasterImage makeIllustration(RasterContext &resources, bool chart) {
  constexpr std::int32_t WIDTH = 320;
  constexpr std::int32_t HEIGHT = 180;
  auto buffer = require(resources.makeBuffer({WIDTH, HEIGHT}), "allocate illustration");
  auto pixels = buffer.pixels();

  for (std::int32_t y = 0; y < HEIGHT; ++y) {
    for (std::int32_t x = 0; x < WIDTH; ++x) {
      const auto offset = (static_cast<std::size_t>(y) * WIDTH + x) * 3;
      const auto hill = 105 + ((x / 17) % 5) * 9;
      const auto sun = (x - 245) * (x - 245) + (y - 38) * (y - 38) < 24 * 24;
      const auto bar = x > 25 && x < 295 && y > 170 - (x / 35) * 17;
      const RgbColor color = chart ? (bar ? RgbColor{56, 184, 160} : RgbColor{32, 40, 64})
        : sun                      ? RgbColor{255, 218, 96}
        : y > hill                 ? RgbColor{40, 128, 88}
                                   : RgbColor{80, 152, 224};

      pixels[offset] = color.red;
      pixels[offset + 1] = color.green;
      pixels[offset + 2] = color.blue;
    }
  }

  return require(std::move(buffer).seal(), "seal illustration");
}

class IllustratedPage final : public Widget {
public:
  IllustratedPage(RasterImage landscape, RasterImage chart, CanvasPixelSize units)
      : landscape_(std::move(landscape)), chart_(std::move(chart)), units_(units) {
    constexpr std::array<std::string_view, 8> CONTENT{
      "PORTALS / TEXT + SIXEL",
      "Two independent images, ordinary terminal text, one output owner.",
      "A small illustrated page",
      "Text above the image remains selectable terminal text.",
      "TEXT OVER IMAGE / Текст поверх изображения",
      "Below the images: UTF-8 / Русский / 界 / cafe\u0301",
      "I images on/off | T overlay on/off | R repaint | Q / Escape / F10 exit",
      "Resize or zoom: restart to negotiate a fresh graphics-unit snapshot."};

    text_.reserve(CONTENT.size());

    for (const auto text : CONTENT) {
      text_.push_back(require(GraphemeText::from(text), "prepare page text"));
    }
  }

  std::expected<void, TreeError> arrange(CellRect area) override {
    const auto bounds = CellRect::from({}, area.size());

    if (!bounds) {
      return std::unexpected(TreeError::INVALID_GEOMETRY);
    }

    bounds_ = *bounds;

    return {};
  }

  void toggleImages() noexcept {
    images_ = !images_;
  }

  void toggleOverlay() noexcept {
    overlay_ = !overlay_;
  }

  std::expected<void, TreeError> paint(PaintContext &context) override {
    const auto size = bounds_.size();
    const CellStyle page{RgbColor{224, 232, 240}, RgbColor{24, 30, 44}};
    const RenderCommand background = FillCommand{bounds_, bounds_, page};

    if (auto result = context.submit(std::span<const RenderCommand>(&background, 1)); !result) {
      return result;
    }

    const auto width = std::max(0, std::min(size.width - 4, 88));
    const auto height = std::max(0, std::min(size.height - 11, 17));

    if (images_ && width > 0 && height > 0) {
      Canvas canvas(context, bounds_);
      const auto firstWidth = width >= 48 ? width * 2 / 3 - 1 : width;
      const CanvasPixelRect first{2 * units_.width + 1, 5 * units_.height + 1,
                                  std::max(1, firstWidth * units_.width - 2), std::max(1, height * units_.height - 2)};

      if (!canvas.image(landscape_, first)) {
        return std::unexpected(TreeError::INVALID_ARGUMENT);
      }

      if (width >= 48) {
        const CanvasPixelRect second{(firstWidth + 4) * units_.width, 5 * units_.height,
                                     (width - firstWidth - 2) * units_.width, height * units_.height};

        if (!canvas.image(chart_, second)) {
          return std::unexpected(TreeError::INVALID_ARGUMENT);
        }
      } else {
        // Narrow viewports retain the second placement as a cropped thumbnail.
        const CanvasPixelRect second{(width / 2 + 2) * units_.width, (6 + height / 2) * units_.height,
                                     width / 2 * units_.width, std::max(1, height / 2) * units_.height};

        if (!canvas.image(chart_, second)) {
          return std::unexpected(TreeError::INVALID_ARGUMENT);
        }
      }

      if (size.width >= 20 && size.height >= 16) {
        // This placement touches the viewport bottom, including a partial sixel band.
        const CanvasPixelRect bottom{(size.width - 10) * units_.width, (size.height - 1) * units_.height,
                                     8 * units_.width, units_.height};

        if (!canvas.image(chart_, bottom)) {
          return std::unexpected(TreeError::INVALID_ARGUMENT);
        }
      }
    }

    const auto line = [&](std::size_t index, std::int32_t row, CellStyle style = {}) {
      const RenderCommand command = TextCommand{{2, row}, text_[index], bounds_, style};

      return context.submit(std::span<const RenderCommand>(&command, 1));
    };

    const CellStyle title{RgbColor{104, 216, 200}, page.background, true};

    for (const auto [index, row] : std::array<std::pair<std::size_t, std::int32_t>, 4>{{{0, 1}, {1, 2}, {2, 3}, {3, 4}}}) {
      if (auto result = line(index, row, index == 0 ? title : page); !result) {
        return result;
      }
    }

    if (overlay_ && height > 1) {
      if (auto result = line(4, 5 + height / 2, title); !result) {
        return result;
      }
    }

    for (std::size_t index = 5; index < text_.size(); ++index) {
      if (auto result = line(index, 6 + height + static_cast<std::int32_t>(index - 5), page); !result) {
        return result;
      }
    }

    return {};
  }

private:
  RasterImage landscape_;
  RasterImage chart_;
  CanvasPixelSize units_;
  std::vector<GraphemeText> text_;
  CellRect bounds_ = require(CellRect::from({}, {}), "empty bounds");
  bool images_{true};
  bool overlay_{true};
};

class PageScene final : public ApplicationScene {
public:
  PageScene(Node<IllustratedPage> page, int seconds) : page_(page), seconds_(seconds) {
  }

  std::expected<bool, TreeError> input(Application &app, const InputEvent &event) override {
    const auto *key = std::get_if<KeyEvent>(&event);
    const auto *text = std::get_if<TextInputEvent>(&event);

    if ((!key && !text) || (key && key->action == KeyAction::RELEASE)) {
      return false;
    }

    const auto scalar = text ? text->scalar : key->scalar;

    if ((key && (key->key == InputKey::ESCAPE || key->key == InputKey::F10)) || scalar == U'q' || scalar == U'Q') {
      app.requestStop();

      return true;
    }

    if (scalar != U'i' && scalar != U'I' && scalar != U't' && scalar != U'T' && scalar != U'r' && scalar != U'R') {
      return false;
    }

    auto edited = app.tree().edit(page_, [scalar](IllustratedPage &page) {
      if (scalar == U'i' || scalar == U'I') {
        page.toggleImages();
      } else if (scalar == U't' || scalar == U'T') {
        page.toggleOverlay();
      }
    });

    if (!edited) {
      return std::unexpected(edited.error());
    }

    require(app.tree().invalidate(page_, Invalidation::PAINT), "invalidate illustration");

    return true;
  }

  std::expected<void, TreeError> afterDispatch(Application &app) override {
    if (seconds_ > 0 && std::chrono::steady_clock::now() - started_ >= std::chrono::seconds(seconds_)) {
      app.requestStop();
    }

    return {};
  }

private:
  Node<IllustratedPage> page_;
  int seconds_;
  std::chrono::steady_clock::time_point started_{std::chrono::steady_clock::now()};
};

int showPage(int seconds) {
  TerminalOptions terminalOptions;

  terminalOptions.max_output_bytes = 8 * 1024 * 1024;
#ifdef _WIN32
  const NativeTerminalHandles handles{reinterpret_cast<std::intptr_t>(GetStdHandle(STD_INPUT_HANDLE)),
                                      reinterpret_cast<std::intptr_t>(GetStdHandle(STD_OUTPUT_HANDLE))};
#else
  const NativeTerminalHandles handles{0, 1};
#endif
  auto native = require(openNativeRasterApplicationTerminal(handles, terminalOptions, {}, 2000ms, false),
                        "open native raster terminal");

  if (native.capabilities.status != TerminalStatus::PROGRESS || !native.capabilities.sixel || !native.capabilities.units_per_cell || !native.capabilities.screen_origin) {
    require(native.terminal->close(), "restore unsupported terminal");

    throw std::runtime_error("SIXEL, graphics-cell geometry or screen-origin negotiation unavailable.");
  }

  const auto metrics = *native.capabilities.units_per_cell;
  const CanvasPixelSize units{static_cast<std::int32_t>(metrics.width), static_cast<std::int32_t>(metrics.height)};
  // This example explicitly targets Windows Terminal's image-erasure and padding behavior.
  // DA1 confirms protocol support only; it does not qualify these three properties.
  constexpr RasterWriterProfile WINDOWS_TERMINAL_PROFILE{1, 1, true, true, true, true};
  const auto viewport = native.capabilities.viewport;
  const SixelRendererOptions encoder{{viewport.width * units.width, viewport.height * units.height}};
  auto renderer = require(createSixelRenderer(WINDOWS_TERMINAL_PROFILE, encoder), "create SIXEL renderer");
  auto resources = require(RasterContext::create(), "create raster resources");
  auto landscape = makeIllustration(resources, false);
  auto chart = makeIllustration(resources, true);
  ApplicationOptions options;

  options.terminal = terminalOptions;
  options.raster.emplace();
  options.raster->renderer = std::move(renderer);
  options.raster->writer.geometry = {units, 1, RasterGeometryProvenance::NEGOTIATED, resources.domainId()};
  options.raster->writer.profile = WINDOWS_TERMINAL_PROFILE;
  options.raster->writer.output_capacity_bytes = terminalOptions.max_output_bytes;
  options.raster->writer.limits.max_output_bytes = terminalOptions.max_output_bytes;

  auto app = require(Application::create(options), "create illustrated application");
  auto page = require(app->tree().emplace<IllustratedPage>(app->root(), std::move(landscape), std::move(chart), units),
                      "mount illustrated page");
  PageScene scene(page, seconds);
  auto result = app->run(scene, *native.terminal);

  if (!result) {
    const auto *terminalError = std::get_if<TerminalError>(&result.error().cause);

    if (terminalError && terminalError->protocol_issue == TerminalProtocolIssue::RASTER_GEOMETRY_CHANGED) {
      std::cerr << "\nTerminal graphics geometry changed. Restart the example to negotiate a fresh grid.\n";

      return 1;
    }

    const auto kind = std::visit([](const auto &cause) {
      if constexpr (requires { cause.kind; }) {
        return static_cast<int>(cause.kind);
      } else {
        return static_cast<int>(cause);
      }
    },
                                 result.error().cause);

    std::cerr << std::format("\nMixed scene failed in phase {}, cause {}, error {}.\n",
                             static_cast<int>(result.error().phase), result.error().cause.index(), kind);

    return 1;
  }

  std::cout << std::format("Mixed scene: {} frames, {} bytes; graphics units/cell {}x{}.\n",
                           result->frames, result->bytes, units.width, units.height);

  return 0;
}
} // namespace

int main(int argc, char **argv) {
  int seconds{};
  bool help{};
  auto cli = lyra::cli()
    | lyra::opt(seconds, "seconds")["--seconds"]("Exit automatically after 0..3600 seconds (default: 0, keys only)")
    | lyra::help(help).description(
      "Show ordinary text and two generated SIXEL images in Windows Terminal, including WSL. "
      "No files or network are used. I toggles images, T toggles text overlay, R repaints; Q, Escape or F10 exits. "
      "Temporarily owns terminal modes and an alternate screen; restores on orderly exit. "
      "Restart after resize/zoom. The graphics grid is limited to 65535 units per axis. "
      "Exit codes: 0 success/help, 2 invalid CLI, 1 negotiation/render/cleanup failure.");
  const auto parsed = cli.parse({argc, argv});

  if (!parsed || seconds < 0 || seconds > 3600) {
    std::cerr << (parsed ? "--seconds must be between 0 and 3600" : parsed.message()) << '\n';

    return 2;
  }

  if (help) {
    std::cout << cli << '\n';

    return 0;
  }

  try {
    return showPage(seconds);
  } catch (const std::exception &error) {
    std::cerr << "Mixed scene: " << error.what() << '\n';

    return 1;
  }
}
