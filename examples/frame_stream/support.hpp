// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#pragma once

#include <portals/application.hpp>

#include <format>
#include <limits>
#include <type_traits>

namespace frame_stream_example {
struct RasterSetup {
  portals::CanvasPixelSize pixels;
  portals::RasterPreparationLimits preparation;
};

// This example fits its image to the negotiated window. Give that finite pixel
// area a conservative linear allowance for sampling, sparse color passes and
// whole-scene bookkeeping. The SDK's general-purpose defaults remain unchanged.
inline std::expected<RasterSetup, portals::SceneWriterError>
rasterSetup(portals::CellSize viewport, portals::CanvasPixelSize units) {
  using namespace portals;
  constexpr std::size_t WORK_PER_PIXEL = 256;
  constexpr std::size_t WORK_PER_ROW = 2048;
  constexpr std::size_t FIXED_RESERVE = RasterPreparationLimits{}.max_work;

  if (viewport.width <= 0 || viewport.height <= 0 || units.width <= 0 || units.height <= 0) {
    return std::unexpected(SceneWriterError{SceneWriterErrorKind::INVALID_ARGUMENT});
  }

  const auto width = std::int64_t(viewport.width) * units.width;
  const auto height = std::int64_t(viewport.height) * units.height;

  if (width > std::numeric_limits<std::int32_t>::max() || height > std::numeric_limits<std::int32_t>::max()) {
    return std::unexpected(SceneWriterError{SceneWriterErrorKind::WORK_LIMIT});
  }

  const auto columns = static_cast<std::size_t>(width);
  const auto rows = static_cast<std::size_t>(height);
  auto available = std::numeric_limits<std::size_t>::max() - FIXED_RESERVE;

  if (rows > available / WORK_PER_ROW) {
    return std::unexpected(SceneWriterError{SceneWriterErrorKind::WORK_LIMIT});
  }

  available -= rows * WORK_PER_ROW;

  if (columns > available / rows / WORK_PER_PIXEL) {
    return std::unexpected(SceneWriterError{SceneWriterErrorKind::WORK_LIMIT});
  }

  RasterSetup result{{static_cast<std::int32_t>(width), static_cast<std::int32_t>(height)}, {}};

  result.preparation.max_work = FIXED_RESERVE + rows * WORK_PER_ROW + columns * rows * WORK_PER_PIXEL;

  return result;
}

inline std::string applicationFailure(const portals::ApplicationError &error) {
  using namespace portals;
  auto message = std::format("FrameStream application failed: phase={}, cause={}",
                             static_cast<int>(error.phase), error.cause.index());

  std::visit([&](const auto &cause) {
    using Cause = std::remove_cvref_t<decltype(cause)>;

    if constexpr (std::is_enum_v<Cause>) {
      message += std::format(", code={}", static_cast<int>(cause));
    } else {
      message += std::format(", kind={}", static_cast<int>(cause.kind));

      if constexpr (std::same_as<Cause, TerminalError>) {
        message += std::format(", native={}, protocol={}", cause.native_code, static_cast<int>(cause.protocol_issue));
      } else if constexpr (std::same_as<Cause, SceneWriterError>) {
        if (cause.kind == SceneWriterErrorKind::WORK_LIMIT) {
          message += " (WORK_LIMIT)";
        }
      }
    }
  },
             error.cause);

  if (error.background) {
    message += std::format(", background={}", static_cast<int>(*error.background));
  }

  if (error.restoration) {
    message += std::format(", restoration_kind={}, restoration_native={}, restoration_protocol={}",
                           static_cast<int>(error.restoration->kind), error.restoration->native_code,
                           static_cast<int>(error.restoration->protocol_issue));
  }

  return message;
}
} // namespace frame_stream_example
