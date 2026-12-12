// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include "../examples/frame_stream/support.hpp"
#include <portals/sixel.hpp>

#include <cstdlib>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace portals;

template <class T, class E> T require(std::expected<T, E> value) {
  if (!value) {
    throw std::runtime_error("Unexpected native-sized SIXEL fixture error");
  }

  return std::move(*value);
}

void checkScaledPreparation() {
  auto resources = require(RasterContext::create());
  auto buffer = require(resources.makeBuffer({256, 144}));
  auto pixels = buffer.pixels();
  constexpr int FRAME = 37;

  // Match the generated source, including its many palette colors.
  for (int y = 0; y < 144; ++y) {
    for (int x = 0; x < 256; ++x) {
      const auto index = (static_cast<std::size_t>(y) * 256 + x) * 3;

      pixels[index] = static_cast<std::uint8_t>((x + FRAME * 2) % 256);
      pixels[index + 1] = static_cast<std::uint8_t>((y * 2 + FRAME) % 256);
      pixels[index + 2] = static_cast<std::uint8_t>((x + y + FRAME) % 256);
    }
  }

  const auto image = require(std::move(buffer).seal());
  constexpr RasterWriterProfile PROFILE{1, 1, true, true, true, true};

  for (const auto viewport : {CellSize{160, 50}, CellSize{384, 108}}) {
    const auto setup = require(frame_stream_example::rasterSetup(viewport, {10, 20}));
    const auto renderer = require(createSixelRenderer(PROFILE, {setup.pixels}));
    const auto height = setup.pixels.width * 9 / 16;
    const CanvasPixelRect destination{0, 0, setup.pixels.width, height};
    const RasterCommand command{image,
                                {0, 0, 256, 144},
                                destination,
                                destination,
                                require(CellRect::from({}, viewport)),
                                {{10, 20}, 1, RasterGeometryProvenance::EXPLICIT_OVERRIDE, resources.domainId()}};
    RasterPreparation preparation(setup.preparation);
    const auto payload = require(renderer->prepare(command, preparation, {}));

    if (!payload.valid() || payload.bytes().empty()) {
      throw std::runtime_error("Native-sized SIXEL preparation returned no output");
    }

    RasterPreparation defaultBudget;
    const auto baseline = renderer->prepare(command, defaultBudget, {});

    if (baseline || baseline.error().kind != SceneWriterErrorKind::WORK_LIMIT) {
      throw std::runtime_error("Fixture no longer reproduces the original default-budget refusal");
    }
  }
}
} // namespace

int main() {
  using namespace portals;
  using namespace frame_stream_example;
  const auto native = rasterSetup({160, 50}, {10, 20});
  const auto hidpi = rasterSetup({384, 108}, {10, 20});

  if (!native || native->pixels.width != 1600 || native->pixels.height != 1000 ||
      native->preparation.max_work <= RasterPreparationLimits{}.max_work || !hidpi ||
      hidpi->preparation.max_work <= native->preparation.max_work) {
    std::cerr << "Native-sized and HiDPI viewports need a finite larger work allowance\n";
    return EXIT_FAILURE;
  }

  if (rasterSetup({0, 50}, {10, 20}) || rasterSetup({160, 50}, {0, 20}) || rasterSetup({-1, 50}, {10, 20}) ||
      rasterSetup({std::numeric_limits<std::int32_t>::max(), 50}, {10, 20}) ||
      rasterSetup({std::numeric_limits<std::int32_t>::max(), std::numeric_limits<std::int32_t>::max()}, {1, 1})) {
    std::cerr << "Invalid or overflowing geometry was accepted\n";
    return EXIT_FAILURE;
  }

  const auto message =
    applicationFailure({ApplicationPhase::DISPATCH, SceneWriterError{SceneWriterErrorKind::WORK_LIMIT}, {}});

  if (message.find("phase=3") == std::string::npos || message.find("WORK_LIMIT") == std::string::npos) {
    std::cerr << "Failure diagnostic lost the actual phase or work-limit cause\n";
    return EXIT_FAILURE;
  }

  const auto transport =
    applicationFailure({ApplicationPhase::FLUSH, TerminalError{TerminalErrorKind::SYSTEM, 123}, {}});

  if (transport.find("native=123") == std::string::npos) {
    std::cerr << "Failure diagnostic lost the native transport code\n";
    return EXIT_FAILURE;
  }

  try {
    checkScaledPreparation();
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
  }

  std::cout << "FrameStream native setup, scaled SIXEL preparation and diagnostics passed\n";
}
