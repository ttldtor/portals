// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include "progress_effect_render.hpp"

namespace portals::detail {
bool renderLoadingEffect(EffectCanvas &canvas, ProgressEffectPreset preset, EffectInput input) noexcept {
  if (preset != ProgressEffectPreset::LOADING_SMOOTH)
    return false;
  const auto filled = static_cast<std::int32_t>(input.progress * canvas.width);
  canvas.repeat(0, 0, filled, U'█');
  canvas.repeat(filled, 0, canvas.width - filled, U'·', EffectTone::DIM);
  return true;
}
} // namespace portals::detail
