// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include "../frame_stream/support.hpp"
#include "book.hpp"

#include <portals/ui.hpp>

#ifdef PORTALS_MIXED_DOCUMENT_SIXEL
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
using mixed_document_example::GeneratedBook;
using Clock = std::chrono::steady_clock;

constexpr std::size_t SHARED_BYTES = 128 * 1024 * 1024;
constexpr std::size_t OUTPUT_BYTES = 8 * 1024 * 1024;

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

void runDocument(bool graphics, int seconds) {
  auto pool = require(BackgroundPool::create(), "create background pool");
  auto budget = require(SourceBudget::create({.maxBytes = SHARED_BYTES}), "create shared document budget");
  auto resources = require(RasterContext::create({.budget = budget}), "create shared raster resources");
  TerminalOptions terminalOptions;
  ApplicationOptions options;
  std::unique_ptr<ApplicationTerminal> terminal;

  terminalOptions.max_output_bytes = OUTPUT_BYTES;
  options.terminal = terminalOptions;
  options.backgroundExecutor = pool.get();

#ifdef PORTALS_MIXED_DOCUMENT_SIXEL
  if (graphics) {
    auto native = require(openNativeRasterApplicationTerminal(handles(), terminalOptions, {}, 2000ms, false),
                          "open native raster terminal");
    const auto &capabilities = native.capabilities;

    if (capabilities.status != TerminalStatus::PROGRESS || !capabilities.sixel || !capabilities.units_per_cell || !capabilities.screen_origin) {
      require(native.terminal->close(), "restore unsupported terminal");
      throw std::runtime_error("SIXEL screen-origin support and graphic cell metrics are required; use --text");
    }

    const auto metrics = *capabilities.units_per_cell;
    const CanvasPixelSize units{static_cast<std::int32_t>(metrics.width), static_cast<std::int32_t>(metrics.height)};
    auto setup = require(frame_stream_example::rasterSetup(capabilities.viewport, units),
                         "configure bounded raster preparation");
    constexpr RasterWriterProfile PROFILE{1, 1, true, true, true, true};

    // The helper includes the whole viewport's conservative preparation work.
    // Its complete encoded/scratch/metadata quota (68 MiB by default) shares
    // the same 128 MiB root as provider storage, source windows and RGB owners.
    setup.preparation.budget = budget;
    options.raster.emplace();
    options.raster->renderer = require(createSixelRenderer(PROFILE, {setup.pixels}), "create SIXEL renderer");
    options.raster->writer.profile = PROFILE;
    options.raster->writer.geometry = {units, 1, RasterGeometryProvenance::NEGOTIATED, resources.domainId()};
    options.raster->writer.preparation = require(RasterPreparationDomain::create(setup.preparation),
                                                 "admit complete raster preparation quota");
    options.raster->writer.output_capacity_bytes = OUTPUT_BYTES;
    options.raster->writer.limits.max_output_bytes = OUTPUT_BYTES;
    terminal = std::move(native.terminal);
  } else
#endif
  {
    terminal = require(openNativeApplicationTerminal(handles(), terminalOptions, 2000ms, false), "open text terminal");
  }

  std::array<RasterImage, 2> images;

  if (graphics) {
    images = require(mixed_document_example::makeImages(resources), "generate two predecoded images");
  }

  auto provider = require(GeneratedBook::create(budget, std::move(images), !graphics), "admit generated book provider");
  auto source = require(MixedDocumentSource::create(provider, budget), "create mixed document source");
  auto app = require(Application::create(options), "create mixed document application");
  // The observer's owning scalar outlives the scene, including exception unwinding.
  std::optional<SourceError> sourceFailure;
  auto scene = require(ManagedScene::create(*app), "create managed document scene");

  require(scene->onError([&sourceFailure, owner = app.get()](const ManagedDiagnostic &diagnostic) {
    if (diagnostic.error.source) {
      sourceFailure = diagnostic.error.source;
      owner->requestStop();
    }
  }),
          "observe document source failures without printing before terminal restoration");

  ui::Ref<MixedDocumentView> view;
  const auto resource = source->resource();
  const auto illustration = provider->firstIllustration(resource);
  const MixedAnchor beginning{resource, GeneratedBook::REVISION, MixedTextPosition{{1, 1}, 0}};

  require(scene->theme(modernTheme()), "install document theme");

  // The mixed view owns its worker binding. No rows, mailbox, image writer or
  // source thread are managed by this client; callbacks remain on the UI owner.
  //! [mixed-document-scene]
  // clang-format off
  require(ui::mount(*scene, ui::vbox(
    ui::label("Mixed document | Up/Down / PageUp/PageDown | F6 links | Enter follows | F10 quit"),
    ui::mixedDocument(view, source).flexY(),
    ui::hbox(
      ui::button("Home", [owner = scene.get(), view, beginning] {
        return revealMixedDocument(*owner, view.node(), beginning);
      }),
      ui::button("Illustration", [owner = scene.get(), view, illustration] {
        return revealMixedDocument(*owner, view.node(), illustration);
      }),
      ui::button("Quit", [owner = app.get()] { owner->requestStop(); })))), "mount mixed document view");
  // clang-format on
  //! [mixed-document-scene]
  require(scene->focus(view.node()), "focus document for scrolling and link activation");
  require(scene->onInput([owner = app.get()](const InputEvent &event) -> std::expected<bool, ManagedError> {
    if (const auto *key = std::get_if<KeyEvent>(&event);
        key && key->action != KeyAction::RELEASE && key->key == InputKey::F10) {
      owner->requestStop();

      return true;
    }

    return false;
  }),
          "bind document quit key");

  auto scope = require(app->scheduler().makeScope(), "create exit timer scope");
  Subscription timeout;

  if (seconds) {
    const auto deadline = Clock::now() + std::chrono::seconds(seconds);
    const auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(deadline.time_since_epoch()).count();

    timeout = require(app->scheduler().at(scope, static_cast<SchedulerTime>(milliseconds), [owner = app.get()] {
      owner->requestStop();
    }),
                      "schedule document exit");
  }

  const auto result = app->run(*scene, *terminal);

  if (!result) {
    const auto *error = std::get_if<TerminalError>(&result.error().cause);

    if (!result.error().restoration && error && error->protocol_issue == TerminalProtocolIssue::RASTER_GEOMETRY_CHANGED) {
      throw std::runtime_error("Raster geometry changed; terminal restored. Restart the example to negotiate new metrics.");
    }

    throw std::runtime_error(frame_stream_example::applicationFailure(result.error()));
  }

  if (sourceFailure) {
    throw std::runtime_error("Mixed document preparation failed: source code " + std::to_string(static_cast<int>(*sourceFailure)));
  }
}
} // namespace

int main(int argc, char **argv) {
  bool help{};
  bool text{};
  int seconds{};
  auto cli = lyra::cli()
    | lyra::opt(text)["--text"]("Text placeholders; no SIXEL queries or images (automatic in a build without SIXEL)")
    | lyra::opt(seconds, "seconds")["--seconds"]("Exit after 0..3600 seconds; default 0 waits for Quit or F10")
    | lyra::help(help).description(
      "Mixed document: a continuously scrolling generated book with text, styled links and two RGB illustrations. "
      "Up/Down and PageUp/PageDown scroll; Home/End navigate boundaries; F6/Shift+F6 selects a visible link, "
      "Enter follows it, Tab/Shift+Tab changes focus, and F10 quits. "
      "Defaults to native screen-origin SIXEL when compiled; --text needs only a cell terminal. "
      "Limits: 48 logical blocks, at most 256 source bytes per fragment, 128 MiB shared logical resource budget, "
      "16384 viewport cells. Owns an alternate screen and terminal modes until orderly restoration. "
      "A changed raster viewport requires restarting after restoration. No files, network, audio or external tools. "
      "--help starts no document, worker or terminal session. "
      "Exit codes: 0 success/help, 2 invalid options, 1 terminal/source/render/cleanup failure.");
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

#ifndef PORTALS_MIXED_DOCUMENT_SIXEL
  text = true;
#endif

  try {
    runDocument(!text, seconds);

    return 0;
  } catch (const std::exception &error) {
    std::cerr << "Mixed document: " << error.what() << '\n';

    return 1;
  }
}
