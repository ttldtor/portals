// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
// Adapted from cli-kit bars.js, Copyright (c) 2026 Ben Gordon, MIT; see vendor/cli-kit/LICENSE.txt.
#include "progress_effect_render.hpp"

namespace portals::detail {
namespace {
using Tone = EffectTone;

std::int32_t roundedProgress(double progress, std::int32_t width) noexcept {
  return static_cast<std::int32_t>(std::floor(progress * width + .5));
}

void pulse(EffectCanvas &c, EffectInput in) noexcept {
  constexpr std::u32string_view WAVE = U"__/\\__";
  const auto filled = roundedProgress(in.progress, c.width);
  const auto phase = (in.frame >> 2) % WAVE.size();

  for (std::int64_t i = 0; i < filled; ++i) {
    const auto index = (i - static_cast<std::int64_t>(phase) + 6) % 6;
    c.put(static_cast<std::int32_t>(i), 0, WAVE[static_cast<std::size_t>(index)], Tone::RED);
  }
  c.repeat(filled, 0, c.width - filled, U'_', Tone::DIM);
}

void drip(EffectCanvas &c, EffectInput in) noexcept {
  const auto filled = static_cast<std::int32_t>(std::floor(in.progress * c.width + 1e-6));
  const auto free = c.width - filled;

  if (free > 0) {
    const auto drop = static_cast<std::int32_t>(std::floor((in.frame % 18) / 18. * free));

    c.repeat(0, 0, drop, U'·', Tone::DIM);
    c.put(drop, 0, U'•', Tone::RED);
    c.repeat(drop + 1, 0, free - drop - 1, U'·', Tone::DIM);
  }
  c.repeat(free, 0, filled, U'●', Tone::RED);
}

void bag(EffectCanvas &c, std::int32_t x, double amount) noexcept {
  constexpr std::u32string_view FRACTIONS = U"▏▎▍▌▋▊▉";
  const auto full = std::clamp(static_cast<int>(std::floor(amount + 1e-9)), 0, 4);
  const auto rest = std::clamp(static_cast<int>(std::floor((amount - full) * 8 + 1e-9)), 0, 7);

  c.put(x, 0, U'[');
  c.repeat(x + 1, 0, full, U'█', Tone::RED);
  if (rest > 0)
    c.put(x + 1 + full, 0, FRACTIONS[static_cast<std::size_t>(rest - 1)], Tone::RED);
  c.repeat(x + 1 + full + (rest > 0 ? 1 : 0), 0, 4 - full - (rest > 0 ? 1 : 0), U' ', Tone::RED);
  c.put(x + 5, 0, U']');
}

void donor(EffectCanvas &c, EffectInput in) noexcept {
  const auto tube = std::max(0, c.width - 12);
  const auto phase = (in.frame >> 1) % 5;

  bag(c, 0, (1 - in.progress) * 4);
  for (std::int64_t i = 0; i < tube; ++i) {
    const bool drop = in.progress > 0 && in.progress < 1 && (i - static_cast<std::int64_t>(phase) + 5) % 5 == 0;
    c.put(static_cast<std::int32_t>(i + 6), 0, drop ? U'•' : U'─', drop ? Tone::RED : Tone::DIM);
  }
  bag(c, tube + 6, in.progress * 4);
}

void stitch(EffectCanvas &c, EffectInput in) noexcept {
  const auto filled = roundedProgress(in.progress, c.width);

  c.repeat(0, 0, filled, U'┼');
  c.repeat(filled, 0, c.width - filled, U'─', Tone::RED);
}

void vein(EffectCanvas &c, EffectInput in) noexcept {
  constexpr std::u32string_view CELLS = U"● · ";
  const auto filled = roundedProgress(in.progress, c.width);
  const auto phase = (in.frame >> 2) % CELLS.size();

  for (std::int64_t i = 0; i < filled; ++i) {
    const auto index = (i - static_cast<std::int64_t>(phase) + 4) % 4;
    c.put(static_cast<std::int32_t>(i), 0, CELLS[static_cast<std::size_t>(index)], Tone::RED);
  }
  c.repeat(filled, 0, c.width - filled, U'─', Tone::DIM);
}

void vials(EffectCanvas &c, EffectInput in) noexcept {
  constexpr std::u32string_view LEVELS = U"▁▂▃▄▅▆▇█";
  constexpr int VIAL_COUNT = 6;
  constexpr int ART_WIDTH = 23;

  for (int k = 0; k < VIAL_COUNT; ++k) {
    const auto amount = std::clamp(in.progress * VIAL_COUNT - k, 0., 1.);
    const auto level = std::clamp(static_cast<int>(std::floor(amount * 8 + 1e-9)), 0, 8);
    const auto x = k * 4;

    c.put(x, 0, U'|');
    c.put(x + 1, 0, level ? LEVELS[static_cast<std::size_t>(level - 1)] : U' ', Tone::RED);
    c.put(x + 2, 0, U'|');
    if (k + 1 < VIAL_COUNT)
      c.put(x + 3, 0, U' ', Tone::DIM);
  }
  c.repeat(ART_WIDTH, 0, std::max(0, c.width - ART_WIDTH), U' ', Tone::DIM);
}
} // namespace

bool renderBloodEffect(EffectCanvas &canvas, ProgressEffectPreset preset, EffectInput input) noexcept {
  switch (preset) {
  case ProgressEffectPreset::BLOOD_PULSE:
    pulse(canvas, input);
    return true;
  case ProgressEffectPreset::BLOOD_DRIP:
    drip(canvas, input);
    return true;
  case ProgressEffectPreset::BLOOD_DONOR:
    donor(canvas, input);
    return true;
  case ProgressEffectPreset::BLOOD_STITCH:
    stitch(canvas, input);
    return true;
  case ProgressEffectPreset::BLOOD_VEIN:
    vein(canvas, input);
    return true;
  case ProgressEffectPreset::BLOOD_VIALS:
    vials(canvas, input);
    return true;
  default:
    return false;
  }
}
} // namespace portals::detail
