// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#pragma once

#include <portals/application.hpp>

namespace canvas_gallery {
// The old session must restore its terminal before another one can take ownership.
inline bool shouldRenegotiate(const portals::ApplicationError &error) noexcept {
  const auto *terminal = std::get_if<portals::TerminalError>(&error.cause);

  return !error.restoration && terminal && terminal->protocol_issue == portals::TerminalProtocolIssue::RASTER_GEOMETRY_CHANGED;
}
} // namespace canvas_gallery
