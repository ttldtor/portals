// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <portals/progress_effect.hpp>
#include <span>
#include <string_view>

namespace portals::detail {
// Private deterministic raster contract. Renderers never allocate, read a clock or retain this canvas.
enum class EffectTone : std::uint8_t {
  NORMAL,
  DIM,
  RED,
  YELLOW,
  GREEN,
  BLUE
};

struct EffectCell {
  char32_t glyph{U' '};
  EffectTone tone{EffectTone::NORMAL};
  std::uint8_t intensity{255};
  std::uint32_t sourceIndex{}; // Bounded scratch ordinal for stable popcorn permutation; ignored by paint.
};

struct EffectInput {
  double progress{};
  std::uint32_t frame{};
  double completion{};
};

struct EffectCanvas {
  std::int32_t width{}, height{};
  std::span<EffectCell> cells;

  void put(std::int32_t x, std::int32_t y, char32_t glyph, EffectTone tone = EffectTone::NORMAL,
           std::uint8_t intensity = 255) noexcept {
    if (x >= 0 && y >= 0 && x < width && y < height)
      cells[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)] = {glyph, tone,
                                                                                                            intensity};
  }

  void text(std::int32_t x, std::int32_t y, std::u32string_view text, EffectTone tone = EffectTone::NORMAL) noexcept {
    for (const auto glyph : text) {
      put(x, y, glyph, tone);
      if (x == INT32_MAX)
        break;
      ++x;
    }
  }

  void repeat(std::int32_t x, std::int32_t y, std::int32_t count, char32_t glyph,
              EffectTone tone = EffectTone::NORMAL) noexcept {
    if (y < 0 || y >= height || count <= 0)
      return;
    const auto first = std::max<std::int64_t>(0, x), last = std::min<std::int64_t>(width, std::int64_t{x} + count);
    for (auto i = first; i < last; ++i)
      put(static_cast<std::int32_t>(i), y, glyph, tone);
  }
};

inline double effectHash(std::int32_t a, std::uint32_t b = 0) noexcept {
  const auto v = std::sin(a * 127.1 + static_cast<double>(b) * 311.7) * 43758.5453;
  return v - std::floor(v);
}

bool renderLoadingEffect(EffectCanvas &canvas, ProgressEffectPreset preset, EffectInput input) noexcept;
bool renderAnimalEffect(EffectCanvas &canvas, ProgressEffectPreset preset, EffectInput input) noexcept;
bool renderBloodEffect(EffectCanvas &canvas, ProgressEffectPreset preset, EffectInput input) noexcept;
bool renderToyEffect(EffectCanvas &canvas, ProgressEffectPreset preset, EffectInput input) noexcept;
} // namespace portals::detail
