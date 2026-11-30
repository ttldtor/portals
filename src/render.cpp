// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0

#include <portals/render.hpp>

#include <algorithm>
#include <array>
#include <limits>
#include <new>
#include <numeric>
#include <stdexcept>
#include <utility>
#include <vector>

namespace portals {
namespace {
bool consume(std::size_t amount, std::size_t cap, std::size_t &used) noexcept {
  if (amount > cap - used) {
    return false;
  }

  used += amount;

  return true;
}

CellRect fillArea(const FillCommand &command, CellRect surface) noexcept {
  return command.area.intersection(command.clip).intersection(surface);
}

struct ShadowRegions {
  std::array<CellRect, 4> areas{*CellRect::from({}, {}), *CellRect::from({}, {}), *CellRect::from({}, {}),
                                *CellRect::from({}, {})};
};

ShadowRegions shadowRegions(const ShadowCommand &command, CellRect surface) noexcept {
  ShadowRegions result;
  const auto area = command.area.intersection(command.clip).intersection(surface);
  const auto covered = area.intersection(command.occluder);

  if (covered.empty()) {
    result.areas[0] = area;
    return result;
  }

  result.areas[0] = *CellRect::from(area.origin(), {area.size().width, covered.origin().y - area.origin().y});
  result.areas[1] =
    *CellRect::from({area.origin().x, covered.bottom()}, {area.size().width, area.bottom() - covered.bottom()});
  result.areas[2] = *CellRect::from({area.origin().x, covered.origin().y},
                                    {covered.origin().x - area.origin().x, covered.size().height});
  result.areas[3] =
    *CellRect::from({covered.right(), covered.origin().y}, {area.right() - covered.right(), covered.size().height});
  return result;
}

ShadowCommand shadowGeometry(const TexturedShadowCommand &command) noexcept {
  const auto &appearance = command.paint->appearance;

  return {command.area,       command.clip,    command.occluder, appearance.color,
          appearance.opacity, appearance.mode, command.paint->z};
}

std::expected<void, RenderError> checkShadow(const ShadowCommand &shadow, CellRect surface, const RenderLimits &limits,
                                             std::size_t &work) noexcept {
  if ((shadow.mode != ShadowMode::NONE && shadow.mode != ShadowMode::OVERLAY && shadow.mode != ShadowMode::SOLID) ||
      shadow.opacity > 100) {
    return std::unexpected(RenderError{RenderErrorKind::INVALID_SHADOW});
  }

  if (shadow.mode == ShadowMode::NONE || (shadow.mode == ShadowMode::OVERLAY && shadow.opacity == 0)) {
    return {};
  }

  for (const auto area : shadowRegions(shadow, surface).areas) {
    const auto width = static_cast<std::size_t>(area.size().width);
    const auto height = static_cast<std::size_t>(area.size().height);

    if (height != 0 && width > (limits.max_work - work) / height / 2) {
      return std::unexpected(RenderError{RenderErrorKind::WORK_LIMIT});
    }

    work += 2 * width * height;
  }

  return {};
}

// Resolve index-only ranges before any allocation or grapheme access.
bool textRange(const TextCommand &command, std::size_t &count) noexcept {
  const auto size = command.text.graphemes().size();
  if (command.firstGrapheme > size) {
    return false;
  }
  const auto available = size - command.firstGrapheme;
  count = command.graphemeCount == std::numeric_limits<std::size_t>::max() ? available : command.graphemeCount;

  return count <= available;
}

// Validate the entire scene before allocation or painting. Offscreen text still
// participates in policy/byte/work limits; clipping is not a way around resource caps.
std::expected<void, RenderError> preflight(std::span<const RenderCommand> commands, CellRect surface,
                                           WidthPolicy policy, const RenderLimits &limits) noexcept {
  if (commands.size() > limits.max_commands) {
    return std::unexpected(RenderError{RenderErrorKind::COMMAND_LIMIT});
  }

  std::size_t text_bytes = 0;
  std::size_t work = 0;

  for (const auto &command : commands) {
    if (const auto *run = std::get_if<TextCommand>(&command)) {
      if (run->text.policy() != policy) {
        return std::unexpected(RenderError{RenderErrorKind::POLICY_MISMATCH});
      }

      std::size_t count{};
      if (!textRange(*run, count)) {
        return std::unexpected(RenderError{RenderErrorKind::INVALID_TEXT_RANGE});
      }
      const auto selected = run->text.graphemes().subspan(run->firstGrapheme, count);
      const auto bytes = selected.empty() ? 0 : selected.back().byte_end - selected.front().byte_begin;

      if (!consume(bytes, limits.max_text_bytes, text_bytes)) {
        return std::unexpected(RenderError{RenderErrorKind::TEXT_BYTE_LIMIT});
      }

      if (!consume(count, limits.max_work, work)) {
        return std::unexpected(RenderError{RenderErrorKind::WORK_LIMIT});
      }
    } else if (const auto *shadow = std::get_if<ShadowCommand>(&command)) {
      const auto checked = checkShadow(*shadow, surface, limits, work);

      if (!checked) {
        return checked;
      }
    } else if (const auto *textured = std::get_if<TexturedShadowCommand>(&command)) {
      if (!textured->paint || !textured->paint->tile || textured->paint->source.empty()) {
        return std::unexpected(RenderError{RenderErrorKind::INVALID_SHADOW});
      }

      const auto &tile = *textured->paint->tile;

      if (tile.policy() != policy) {
        return std::unexpected(RenderError{RenderErrorKind::POLICY_MISMATCH});
      }

      if (!consume(tile.byteSize(), limits.max_text_bytes, text_bytes)) {
        return std::unexpected(RenderError{RenderErrorKind::TEXT_BYTE_LIMIT});
      }

      const auto checked = checkShadow(shadowGeometry(*textured), surface, limits, work);

      if (!checked) {
        return checked;
      }
    } else {
      const auto area = fillArea(std::get<FillCommand>(command), surface);
      const auto width = static_cast<std::size_t>(area.size().width);
      const auto height = static_cast<std::size_t>(area.size().height);

      if (height != 0 && width > (limits.max_work - work) / height) {
        return std::unexpected(RenderError{RenderErrorKind::WORK_LIMIT});
      }

      work += width * height;
    }
  }

  return {};
}

std::int32_t zOrder(const RenderCommand &command) noexcept {
  return std::visit(
    [](const auto &value) {
      if constexpr (std::same_as<std::remove_cvref_t<decltype(value)>, TexturedShadowCommand>) {
        return value.paint->z;
      } else {
        return value.z;
      }
    },
    command);
}

std::expected<void, CellBufferError> paintText(CellBuffer &buffer, const TextCommand &command,
                                               CellRect surface) noexcept {
  const auto clip = command.clip.intersection(surface);

  if (clip.empty() || command.origin.y < clip.origin().y || command.origin.y >= clip.bottom()) {
    return {};
  }

  std::int64_t x = command.origin.x;
  const auto graphemes = command.text.graphemes();

  const auto count = command.graphemeCount == std::numeric_limits<std::size_t>::max()
                       ? graphemes.size() - command.firstGrapheme
                       : command.graphemeCount;
  const auto last = command.firstGrapheme + count;

  for (auto i = command.firstGrapheme; i < last; ++i) {
    if (x >= clip.right()) {
      break;
    }

    const auto end = x + graphemes[i].cells;

    // Clip whole grapheme footprints. Emitting just a wide lead or continuation would
    // disagree with CellBuffer ownership and with the terminal's cursor advancement.
    if (x >= clip.origin().x && end <= clip.right()) {
      const auto written = buffer.put({static_cast<std::int32_t>(x), command.origin.y}, command.text, i, command.style);

      if (!written) {
        return written;
      }
    }

    x = end;
  }

  return {};
}

std::expected<void, CellBufferError> paintFill(CellBuffer &buffer, const FillCommand &command, CellRect surface,
                                               const GraphemeText &space) noexcept {
  const auto area = fillArea(command, surface);

  if (area.empty()) {
    return {};
  }

  for (auto y = area.origin().y; y < area.bottom(); ++y) {
    for (auto x = area.origin().x; x < area.right(); ++x) {
      const auto written = buffer.put({x, y}, space, 0, command.style);

      if (!written) {
        return written;
      }
    }
  }

  return {};
}

RgbColor tinted(RgbColor original, RgbColor color, std::uint8_t opacity) noexcept {
  const auto blend = [opacity](std::uint8_t from, std::uint8_t to) {
    return static_cast<std::uint8_t>((from * (100 - opacity) + to * opacity + 50) / 100);
  };

  return {blend(original.red, color.red), blend(original.green, color.green), blend(original.blue, color.blue)};
}

CellStyle shadowStyle(CellStyle original, const ShadowCommand &command) noexcept {
  if (command.mode == ShadowMode::SOLID) {
    return {.background = command.color};
  }

  if (original.foreground) {
    original.foreground = tinted(*original.foreground, command.color, command.opacity);
  }

  if (original.background) {
    original.background = tinted(*original.background, command.color, command.opacity);
  }

  return original;
}

std::expected<void, CellBufferError> paintShadowGrapheme(CellBuffer &buffer, CellRect footprint, CellStyle original,
                                                         const ShadowCommand &command,
                                                         const GraphemeText &space) noexcept {
  const auto style = shadowStyle(original, command);

  if (command.mode == ShadowMode::OVERLAY) {
    return buffer.restyle(footprint.origin(), style);
  }

  for (auto column = footprint.origin().x; column < footprint.right(); ++column) {
    const auto changed = buffer.put({column, footprint.origin().y}, space, 0, style);

    if (!changed) {
      return changed;
    }
  }

  return {};
}

std::expected<void, CellBufferError> paintShadowRegion(CellBuffer &buffer, CellRect area, CellRect clip,
                                                       const ShadowCommand &command,
                                                       const GraphemeText &space) noexcept {
  for (auto y = area.origin().y; y < area.bottom(); ++y) {
    for (auto x = area.origin().x; x < area.right();) {
      const auto cell = *buffer.at({x, y});
      const auto lead = cell.cell.kind == CellKind::CONTINUATION ? x - 1 : x;
      const auto first = *buffer.at({lead, y});
      const auto footprint = *CellRect::from({lead, y}, {first.cell.columns, 1});

      x = footprint.right();

      if (!clip.contains(footprint) || !footprint.intersection(command.occluder).empty()) {
        continue;
      }

      const auto painted = paintShadowGrapheme(buffer, footprint, first.style, command, space);

      if (!painted) {
        return painted;
      }
    }
  }

  return {};
}

std::expected<void, CellBufferError> paintShadow(CellBuffer &buffer, const ShadowCommand &command, CellRect surface,
                                                 const GraphemeText &space) noexcept {
  if (command.mode == ShadowMode::NONE || (command.mode == ShadowMode::OVERLAY && command.opacity == 0)) {
    return {};
  }

  const auto clip = command.clip.intersection(surface);

  for (const auto area : shadowRegions(command, surface).areas) {
    const auto painted = paintShadowRegion(buffer, area, clip, command, space);

    if (!painted) {
      return painted;
    }
  }

  return {};
}

std::optional<std::size_t> textureCell(const TexturedShadowCommand &command, std::int32_t x, std::int32_t y) noexcept {
  const auto &tile = *command.paint->tile;
  const auto size = tile.size();
  // Expand before subtracting: two int32 coordinates need not have an int32 difference.
  const auto column = (static_cast<std::int64_t>(x) - command.area.origin().x) % size.width;
  const auto row = (static_cast<std::int64_t>(y) - command.area.origin().y) % size.height;

  return tile.graphemeIndex(static_cast<std::size_t>((column + size.width) % size.width),
                            static_cast<std::size_t>((row + size.height) % size.height));
}

bool textureCovers(const TexturedShadowCommand &command, CellRect footprint, CellRect clip) noexcept {
  if (!command.area.contains(footprint) || !clip.contains(footprint) ||
      !footprint.intersection(command.occluder).empty()) {
    return false;
  }

  for (auto column = footprint.origin().x; column < footprint.right(); ++column) {
    if (!textureCell(command, column, footprint.origin().y)) {
      return false;
    }
  }

  return true;
}

std::expected<void, CellBufferError> paintTextureGrapheme(CellBuffer &buffer, CellRect footprint, CellStyle original,
                                                          const TexturedShadowCommand &command,
                                                          const ShadowCommand &geometry) noexcept {
  if (geometry.mode == ShadowMode::OVERLAY) {
    return buffer.restyle(footprint.origin(), shadowStyle(original, geometry));
  }

  const CellStyle style{.foreground = geometry.color, .background = original.background};

  for (auto column = footprint.origin().x; column < footprint.right(); ++column) {
    const auto changed = buffer.put({column, footprint.origin().y}, command.paint->tile->text(),
                                    *textureCell(command, column, footprint.origin().y), style);

    if (!changed) {
      return changed;
    }
  }

  return {};
}

std::expected<void, CellBufferError> paintTextureRegion(CellBuffer &buffer, CellRect region, CellRect clip,
                                                        const TexturedShadowCommand &command) noexcept {
  const auto geometry = shadowGeometry(command);

  for (auto y = region.origin().y; y < region.bottom(); ++y) {
    for (auto x = region.origin().x; x < region.right();) {
      const auto cell = *buffer.at({x, y});
      const auto lead = cell.cell.kind == CellKind::CONTINUATION ? x - 1 : x;
      const auto first = *buffer.at({lead, y});
      const auto footprint = *CellRect::from({lead, y}, {first.cell.columns, 1});

      x = footprint.right();

      if (!textureCovers(command, footprint, clip)) {
        continue;
      }

      const auto changed = paintTextureGrapheme(buffer, footprint, first.style, command, geometry);

      if (!changed) {
        return changed;
      }
    }
  }

  return {};
}

std::expected<void, CellBufferError> paintShadow(CellBuffer &buffer, const TexturedShadowCommand &command,
                                                 CellRect surface, const GraphemeText &) noexcept {
  const auto geometry = shadowGeometry(command);

  if (geometry.mode == ShadowMode::NONE || (geometry.mode == ShadowMode::OVERLAY && geometry.opacity == 0)) {
    return {};
  }

  const auto clip = command.clip.intersection(surface);

  for (const auto area : shadowRegions(geometry, surface).areas) {
    const auto painted = paintTextureRegion(buffer, area, clip, command);

    if (!painted) {
      return painted;
    }
  }

  return {};
}

} // namespace

std::expected<CellBuffer, RenderError> renderFullFrame(CellSize size, std::span<const RenderCommand> commands,
                                                       WidthPolicy policy, RenderLimits limits) {
  const auto surface = *CellRect::from({0, 0}, size.normalized());
  const auto checked = preflight(commands, surface, policy, limits);

  if (!checked) {
    return std::unexpected(checked.error());
  }

  auto buffer = CellBuffer::from(size, policy, limits.buffer);

  if (!buffer) {
    return std::unexpected(RenderError{RenderErrorKind::BUFFER_ERROR, buffer.error()});
  }

  try {
    std::vector<std::size_t> order(commands.size());

    std::iota(order.begin(), order.end(), std::size_t{0});
    // Stable ordering makes equal-z overlap follow the original command order.
    // Only indices move; commands and borrowed text keep their original lifetime.
    std::ranges::stable_sort(order, [commands](std::size_t left, std::size_t right) {
      return zOrder(commands[left]) < zOrder(commands[right]);
    });

    const auto space = GraphemeText::from(" ", policy);

    for (const auto index : order) {
      const auto &command = commands[index];
      const auto painted = std::visit(
        [&](const auto &value) -> std::expected<void, CellBufferError> {
          using T = std::decay_t<decltype(value)>;

          if constexpr (std::same_as<T, TextCommand>) {
            return paintText(*buffer, value, surface);
          } else if constexpr (std::same_as<T, FillCommand>) {
            return paintFill(*buffer, value, surface, *space);
          } else {
            return paintShadow(*buffer, value, surface, *space);
          }
        },
        command);

      if (!painted) {
        return std::unexpected(RenderError{RenderErrorKind::BUFFER_ERROR, painted.error()});
      }
    }

    return std::move(*buffer);
  } catch (const std::bad_alloc &) {
    return std::unexpected(RenderError{RenderErrorKind::ALLOCATION_FAILURE});
  } catch (const std::length_error &) {
    return std::unexpected(RenderError{RenderErrorKind::ALLOCATION_FAILURE});
  }
}
} // namespace portals
