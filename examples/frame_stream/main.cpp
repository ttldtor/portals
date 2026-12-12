// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include "support.hpp"
#include <portals/application.hpp>
#include <portals/canvas_view.hpp>
#include <portals/grid.hpp>
#include <portals/sixel.hpp>
#include <portals/ui_canvas_view.hpp>
#include <portals/ui_controls.hpp>
#include <portals/ui_mount.hpp>

#include <lyra/lyra.hpp>

#include <chrono>
#include <cstdint>
#include <format>
#include <iostream>
#include <optional>
#include <span>
#include <stdexcept>
#include <thread>
#include <type_traits>

#ifdef _WIN32
#  define NOMINMAX
#  include <windows.h>
#endif

namespace {
using namespace portals;
using namespace std::chrono_literals;

constexpr RasterExtent SOURCE_EXTENT{256, 144};
constexpr std::uint32_t SOURCE_FPS = 60;
constexpr std::uint32_t OUTPUT_FPS = 25;

template <class T, class E>
T require(std::expected<T, E> result, const char *operation) {
  if (!result) {
    throw std::runtime_error(operation);
  }

  if constexpr (!std::is_void_v<T>) {
    return std::move(*result);
  }
}

bool exitRequested(const InputEvent &event) {
  if (const auto *text = std::get_if<TextInputEvent>(&event)) {
    return text->scalar == U'q' || text->scalar == U'Q';
  }

  if (const auto *key = std::get_if<KeyEvent>(&event); key && key->action != KeyAction::RELEASE) {
    return key->key == InputKey::ESCAPE || key->key == InputKey::F10 || (key->key == InputKey::CHARACTER && (key->scalar == U'q' || key->scalar == U'Q'));
  }

  return false;
}

void produce(const RasterContext &resources, FrameProducer producer, std::stop_token stop,
             std::size_t frames, std::size_t &published) {
  const auto interval = std::chrono::duration_cast<std::chrono::nanoseconds>(1s) / SOURCE_FPS;
  auto next = std::chrono::steady_clock::now();

  for (std::size_t frame = 0; frame < frames && !stop.stop_requested(); ++frame) {
    auto buffer = resources.makeBuffer(SOURCE_EXTENT);

    if (!buffer) {
      (void)producer.fail(buffer.error());

      return;
    }

    auto pixels = buffer->pixels();

    for (int y = 0; y < SOURCE_EXTENT.height; ++y) {
      for (int x = 0; x < SOURCE_EXTENT.width; ++x) {
        const auto index = (static_cast<std::size_t>(y) * SOURCE_EXTENT.width + x) * 3;

        pixels[index] = static_cast<std::uint8_t>((x + frame * 2) % 256);
        pixels[index + 1] = static_cast<std::uint8_t>((y * 2 + frame) % 256);
        pixels[index + 2] = static_cast<std::uint8_t>((x + y + frame) % 256);
      }
    }

    auto image = std::move(*buffer).seal();

    if (!image) {
      (void)producer.fail(image.error());

      return;
    }

    auto admitted = producer.publish(*image);

    if (!admitted) {
      (void)producer.fail(admitted.error());

      return;
    }

    ++published;
    next += interval;
    std::this_thread::sleep_until(next);
  }

  if (stop.stop_requested()) {
    (void)producer.cancel();
  } else {
    (void)producer.finish();
  }
}

int play(int seconds) {
  TerminalOptions terminalOptions;

  terminalOptions.max_output_bytes = 8 * 1024 * 1024;
#ifdef _WIN32
  const NativeTerminalHandles handles{reinterpret_cast<std::intptr_t>(GetStdHandle(STD_INPUT_HANDLE)),
                                      reinterpret_cast<std::intptr_t>(GetStdHandle(STD_OUTPUT_HANDLE))};
#else
  const NativeTerminalHandles handles{0, 1};
#endif
  auto native = require(openNativeRasterApplicationTerminal(handles, terminalOptions, {}, 2000ms, false),
                        "open raster terminal");

  if (native.capabilities.status != TerminalStatus::PROGRESS || !native.capabilities.sixel || !native.capabilities.units_per_cell || !native.capabilities.screen_origin) {
    require(native.terminal->close(), "restore unsupported terminal");

    throw std::runtime_error("SIXEL screen-origin mode and graphics-cell geometry are required");
  }

  const auto metrics = *native.capabilities.units_per_cell;
  const CanvasPixelSize units{static_cast<std::int32_t>(metrics.width), static_cast<std::int32_t>(metrics.height)};
  const auto viewport = native.capabilities.viewport;
  const auto setup = require(frame_stream_example::rasterSetup(viewport, units), "configure viewport preparation");
  // Qualification is specific to Windows Terminal; a DA1 response alone does not establish it.
  constexpr RasterWriterProfile PROFILE{1, 1, true, true, true, true};
  auto renderer = require(createSixelRenderer(PROFILE, {setup.pixels}),
                          "create SIXEL renderer");
  //! [stream-domain]
  auto resources = require(RasterContext::create(), "create resource domain");
  auto frames = require(resources.makeFrameStream(), "create frame stream");
  //! [stream-domain]
  ApplicationOptions options;

  options.framesPerSecond = OUTPUT_FPS;
  options.terminal = terminalOptions;
  options.raster.emplace();
  options.raster->renderer = std::move(renderer);
  options.raster->writer.geometry = {units, 1, RasterGeometryProvenance::NEGOTIATED, resources.domainId()};
  options.raster->writer.profile = PROFILE;
  options.raster->writer.preparation = require(RasterPreparationDomain::create(setup.preparation),
                                               "create viewport preparation budget");
  options.raster->writer.output_capacity_bytes = terminalOptions.max_output_bytes;
  options.raster->writer.limits.max_output_bytes = terminalOptions.max_output_bytes;

  //! [stream-view]
  auto app = require(Application::create(options), "create application");
  auto scene = require(ManagedScene::create(*app), "create managed scene");
  std::optional<FramePresentationOutcome> outcome;
  CanvasViewOptions view;

  view.onFinished = [&](FramePresentationOutcome result) {
    outcome = std::move(result);
    app->requestStop();
  };
  require(ui::mount(*scene, ui::vbox(ui::label("FrameStream: source 60 FPS / output capped at 25 FPS; Q exits").height(1), ui::canvasView(std::move(frames.consumer), std::move(view)).id("video"))), "mount stream page");
  //! [stream-view]
  require(scene->onInput([&](const InputEvent &event) -> std::expected<bool, ManagedError> {
    const bool exit = exitRequested(event);

    if (exit) {
      app->requestStop();
    }

    return exit;
  }),
          "bind exit keys");

  std::size_t published{};
  std::jthread source([&, producer = std::move(frames.producer)](std::stop_token stop) mutable {
    produce(resources, std::move(producer), stop, static_cast<std::size_t>(seconds) * SOURCE_FPS, published);
  });
  auto result = app->run(*scene, *native.terminal);

  // Decoder/source ownership stays with the application, after the UI restored the terminal.
  source.request_stop();
  source.join();

  if (!result) {
    const auto *error = std::get_if<TerminalError>(&result.error().cause);

    if (error && error->protocol_issue == TerminalProtocolIssue::RASTER_GEOMETRY_CHANGED) {
      std::cerr << "\nTerminal graphics geometry changed. Restart the example to negotiate a fresh grid.\n";
    } else {
      std::cerr << '\n'
                << frame_stream_example::applicationFailure(result.error()) << '\n';
    }

    return 1;
  }

  if (outcome && outcome->status == FramePresentationStatus::FAILED) {
    std::cerr << "\nFrameStream source or presentation failed.\n";

    return 1;
  }

  std::cout << std::format("Published {} source frames; accepted {} scene batches, wrote {} bytes.\n",
                           published, result->frames, result->bytes);

  return 0;
}
} // namespace

int main(int argc, char **argv) {
  int seconds = 5;
  bool help{};
  auto cli = lyra::cli()
    | lyra::opt(seconds, "seconds")["--seconds"]("Source duration: 1..3600 seconds (default: 5)")
    | lyra::help(help).description(
      "Animate a generated RGB source through FrameStream and Canvas-view in Windows Terminal, including WSL. "
      "Source 60 FPS, output capped at 25 FPS. No media files, network, audio or external tools. "
      "Q, Escape or F10 exits. Temporarily owns terminal modes and an alternate screen; restores on orderly exit. "
      "Restart after resize/zoom. Exit codes: 0 success/help, 2 invalid CLI, 1 startup/source/render/cleanup failure.");
  const auto parsed = cli.parse({argc, argv});

  if (!parsed || seconds < 1 || seconds > 3600) {
    std::cerr << (parsed ? "--seconds must be between 1 and 3600" : parsed.message()) << '\n';

    return 2;
  }

  if (help) {
    std::cout << cli << '\n';

    return 0;
  }

  try {
    return play(seconds);
  } catch (const std::exception &error) {
    std::cerr << "FrameStream: " << error.what() << '\n';

    return 1;
  }
}
