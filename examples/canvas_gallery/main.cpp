// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include "../frame_stream/support.hpp"
#include "scene.hpp"
#include "session.hpp"

#ifdef PORTALS_CANVAS_GALLERY_SIXEL
#  include <portals/sixel.hpp>
#endif

#include <lyra/lyra.hpp>

#include <chrono>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <type_traits>

#ifdef _WIN32
#  define NOMINMAX
#  include <windows.h>
#endif

namespace {
using namespace portals;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

template <class T, class E>
T require(std::expected<T, E> result, const char *operation) {
  if (!result) {
    throw std::runtime_error(operation);
  }

  if constexpr (!std::is_void_v<T>) {
    return std::move(*result);
  }
}

NativeTerminalHandles handles() {
#ifdef _WIN32
  return {reinterpret_cast<std::intptr_t>(GetStdHandle(STD_INPUT_HANDLE)),
          reinterpret_cast<std::intptr_t>(GetStdHandle(STD_OUTPUT_HANDLE))};
#else
  return {0, 1};
#endif
}

struct SessionResult {
  bool resized{};
  bool sourceFailed{};
};

SessionResult runSession(bool graphics, std::optional<Clock::time_point> deadline) {
  auto pool = require(BackgroundPool::create(), "create background pool");
  TerminalOptions terminalOptions;

  terminalOptions.max_output_bytes = 8 * 1024 * 1024;

  ApplicationOptions options;
  std::unique_ptr<ApplicationTerminal> terminal;

  options.terminal = terminalOptions;
  options.framesPerSecond = 25;
  options.backgroundExecutor = pool.get();

  auto resources = require(RasterContext::create(), "create raster resources");

#ifdef PORTALS_CANVAS_GALLERY_SIXEL
  if (graphics) {
    auto native = require(openNativeRasterApplicationTerminal(handles(), terminalOptions, {}, 2000ms, false),
                          "open raster terminal");
    const auto &capabilities = native.capabilities;

    if (capabilities.status != TerminalStatus::PROGRESS || !capabilities.sixel || !capabilities.units_per_cell || !capabilities.screen_origin) {
      require(native.terminal->close(), "restore unsupported terminal");
      throw std::runtime_error("SIXEL screen-origin geometry is required; use --text for cell-only Canvas");
    }

    const auto metrics = *capabilities.units_per_cell;
    const CanvasPixelSize units{static_cast<std::int32_t>(metrics.width), static_cast<std::int32_t>(metrics.height)};
    const auto setup = require(frame_stream_example::rasterSetup(capabilities.viewport, units),
                               "configure viewport preparation");
    constexpr RasterWriterProfile PROFILE{1, 1, true, true, true, true};

    options.raster.emplace();
    options.raster->renderer = require(createSixelRenderer(PROFILE, {setup.pixels}), "create SIXEL renderer");
    options.raster->writer.profile = PROFILE;
    options.raster->writer.geometry = {units, 1, RasterGeometryProvenance::NEGOTIATED, resources.domainId()};
    options.raster->writer.preparation = require(RasterPreparationDomain::create(setup.preparation),
                                                 "create viewport preparation budget");
    options.raster->writer.output_capacity_bytes = terminalOptions.max_output_bytes;
    options.raster->writer.limits.max_output_bytes = terminalOptions.max_output_bytes;
    terminal = std::move(native.terminal);
  } else
#endif
  {
    terminal = require(openNativeApplicationTerminal(handles(), terminalOptions, 2000ms, false), "open text terminal");
  }

  auto app = require(Application::create(options), "create application");
  auto scene = require(ManagedScene::create(*app), "create managed scene");
  canvas_gallery::GalleryScene gallery(*app, *scene, resources, graphics);
  auto scope = require(app->scheduler().makeScope(), "create gallery timer scope");
  Subscription timeout;

  if (deadline) {
    const auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(deadline->time_since_epoch()).count();

    timeout = require(app->scheduler().at(scope, static_cast<SchedulerTime>(milliseconds), [&] {
      app->requestStop();
    }),
                      "schedule gallery exit");
  }

  gallery.startSource();
  auto result = app->run(*scene, *terminal);

  // Application owns terminal restoration; only then join the generated source.
  gallery.stopSource();
  const bool failed = gallery.sourceFailed();

  scene.reset();

  if (!result) {
    if (canvas_gallery::shouldRenegotiate(result.error())) {
      return {true, failed};
    }

    throw std::runtime_error(frame_stream_example::applicationFailure(result.error()));
  }

  return {false, failed};
}
} // namespace

int main(int argc, char **argv) {
  bool help{};
  bool text{};
  int seconds{};
  auto cli = lyra::cli()
    | lyra::opt(text)["--text"]("Cell-only Canvas; no SIXEL probing or graphics output")
    | lyra::opt(seconds, "seconds")["--seconds"]("Exit after 1..3600 seconds; default 0 waits for Quit")
    | lyra::help(help).description(
      "Portals Canvas gallery: points/lines, static RGB and FrameStream animation, image visibility and a modal. "
      "Tab/Shift+Tab moves focus, Enter activates a button, Escape closes a modal; F10 quits. "
      "SIXEL targets Windows Terminal, including WSL; resize/zoom recreates the gallery session and resets controls. "
      "Owns an alternate screen and terminal modes until orderly exit. No files, network, audio or external tools. "
      "Exit codes: 0 success/help, 2 invalid CLI, 1 terminal/source/render/cleanup failure.");
  const auto parsed = cli.parse({argc, argv});

  if (!parsed) {
    std::cerr << parsed.message() << '\n'
              << cli << '\n';
    return 2;
  }

  if (help) {
    std::cout << cli << '\n';
    return 0;
  }

  if (seconds < 0 || seconds > 3600) {
    std::cerr << "--seconds must be between 0 and 3600\n";
    return 2;
  }

#ifndef PORTALS_CANVAS_GALLERY_SIXEL
  text = true;
#endif
  const auto deadline = seconds ? std::optional{Clock::now() + std::chrono::seconds(seconds)} : std::nullopt;

  try {
    do {
      const auto result = runSession(!text, deadline);

      if (result.sourceFailed) {
        throw std::runtime_error("Generated image source failed");
      }

      if (!result.resized) {
        return 0;
      }
    } while (!deadline || Clock::now() < *deadline);

    return 0;
  } catch (const std::exception &error) {
    std::cerr << "Canvas gallery: " << error.what() << '\n';
    return 1;
  }
}
