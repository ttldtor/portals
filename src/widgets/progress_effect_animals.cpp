// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
// Adapted from cli-kit bars.js, Copyright (c) 2026 Ben Gordon, MIT; see vendor/cli-kit/LICENSE.txt.
#include "progress_effect_render.hpp"

namespace portals::detail {
namespace {
using Tone = EffectTone;

// The original artwork assumes each animal fits. For smaller canvases, render
// against its minimum width and let the canvas clip the visible prefix.
std::int32_t widthFor(const EffectCanvas &canvas, std::int32_t minimum) noexcept {
  return std::max(canvas.width, minimum);
}

std::int32_t position(double progress, std::int32_t distance) noexcept {
  return static_cast<std::int32_t>(std::floor(progress * distance));
}

void bunny(EffectCanvas &c, EffectInput in) noexcept {
  const auto w = widthFor(c, 5);
  const auto x = position(in.progress, w - 5);

  for (std::int64_t i = 0; i < w; ++i) {
    if (i >= x && i < std::int64_t{x} + 5)
      continue;
    const bool eaten = i < x;
    const bool carrot = i % 3 == 1 && i != std::int64_t{x} - 1 && i != std::int64_t{x} + 5;
    c.put(static_cast<std::int32_t>(i), 0, carrot ? (eaten ? U'.' : U'v') : U' ', eaten ? Tone::NORMAL : Tone::DIM);
  }
  c.text(x, 0, in.progress >= 1 ? (in.completion > .4 ? U"(^.^)" : U"(\\_/)") : (x % 3 ? U"(|_|)" : U"(\\_/)"));
}

void worm(EffectCanvas &c, EffectInput in) noexcept {
  const auto w = widthFor(c, 5);
  const auto half = (w - 5) / 2;
  const auto k = static_cast<std::int32_t>(std::floor(in.progress * 2 * half + 1e-9));
  const auto x = in.progress >= 1 ? w - 5 : 2 * (k / 2);
  const bool bent = k % 2 != 0;

  c.repeat(0, 0, x + (bent ? 2 : 0), U'_');
  c.text(x + (bent ? 2 : 0), 0, bent ? U"/\\o" : U"----o", Tone::GREEN);
  c.repeat(x + 5, 0, w - x - 5, U'·', Tone::DIM);
}

void frog(EffectCanvas &c, EffectInput in) noexcept {
  const auto w = widthFor(c, 2);
  const auto n = (w - 2) / 6;
  const auto s = in.progress * n;
  const auto k = std::min(n, static_cast<std::int32_t>(std::floor(s + 1e-9)));
  const auto q = k < n ? s - k : 0.;
  const auto air = q > .6 ? 1 + std::min(4, static_cast<int>(std::floor((q - .6) / .4 * 5))) : 0;
  constexpr std::u32string_view TRAIL = U".·'·.";

  for (std::int64_t i = 0; i < w; ++i) {
    if (i == 0) {
      c.put(0, 0, U' ', Tone::DIM);
      continue;
    }
    const auto j = (i - 1) / 6;
    const auto d = (i - 1) % 6;
    char32_t glyph = U' ';
    auto tone = Tone::DIM;

    if (j <= n && !(j == n && d != 0)) {
      if (d == 0) {
        glyph = j == k && !air ? U'@' : U'o';
        tone = j == k && !air ? Tone::GREEN : (j <= k ? Tone::NORMAL : Tone::DIM);
      } else if (j < k || (j == k && air && d < air)) {
        glyph = TRAIL[static_cast<std::size_t>(d - 1)];
        tone = Tone::NORMAL;
      } else if (j == k && air && d == air) {
        glyph = U'@';
        tone = Tone::GREEN;
      }
    }
    c.put(static_cast<std::int32_t>(i), 0, glyph, tone);
  }
}

void lizard(EffectCanvas &c, EffectInput in) noexcept {
  const auto w = widthFor(c, 6);
  const auto reach = w - 6;
  const auto len = in.progress < 1 ? position(in.progress, reach)
                                   : static_cast<std::int32_t>(std::floor(reach * (1 - in.completion) + 1e-9));
  const auto tone = in.progress < 1. / 3 ? Tone::BLUE : in.progress < 2. / 3 ? Tone::YELLOW : Tone::GREEN;

  c.text(0, 0, U"@=(o>", tone);
  if (in.progress >= 1 && in.completion >= 1) {
    c.repeat(5, 0, w - 5, U' ', Tone::DIM);
    return;
  }
  c.repeat(5, 0, len, U'─', Tone::RED);
  if (in.progress < 1) {
    c.repeat(5 + len, 0, reach - len, U' ', Tone::DIM);
    c.put(w - 1, 0, (in.frame >> 2) % 2 ? U'*' : U'+');
  } else {
    c.put(5 + len, 0, U'*', Tone::RED);
    c.repeat(6 + len, 0, reach - len, U' ', Tone::DIM);
  }
}

void spider(EffectCanvas &c, EffectInput in) noexcept {
  const auto w = widthFor(c, 1);
  const auto x = position(in.progress, w - 1);

  c.repeat(0, 0, x, U'─');
  c.put(x, 0, in.progress < 1 && (in.frame >> 3) % 2 ? U'Ж' : U'ж');
  c.repeat(x + 1, 0, w - 1 - x, U'·', Tone::DIM);
}

void ducks(EffectCanvas &c, EffectInput in) noexcept {
  const auto w = widthFor(c, 5);
  const auto s = in.progress * 5;
  const auto n = std::min(5, static_cast<int>(std::floor(s + 1e-9)));
  const auto shiftedFrame = in.frame >> 3;

  for (std::uint64_t i = 0; i < static_cast<std::uint64_t>(w); ++i) {
    c.put(static_cast<std::int32_t>(i), 0, (i + shiftedFrame) % 4 < 2 ? U'~' : U'-', Tone::DIM);
  }
  c.text(w - 5, 0, U"_(o)>");
  for (int k = 0; k < 5; ++k) {
    const auto slot = w - 5 - 4 * (k + 1);
    if (k < n)
      c.text(slot, 0, U"_o>", Tone::YELLOW);
    else if (k == n)
      c.text(static_cast<std::int32_t>(std::floor((s - n) * (slot + 3))) - 3, 0, U"_o>", Tone::YELLOW);
  }
}

void snail(EffectCanvas &c, EffectInput in) noexcept {
  const auto w = widthFor(c, 3);
  const auto x = position(in.progress, w - 3);

  c.repeat(0, 0, x, U'_');
  c.text(x, 0, in.progress >= 1 && in.completion > .5 ? U"_@ " : (in.frame >> 4) % 4 ? U"_@\"" : U"_@'");
  c.repeat(x + 3, 0, w - 3 - x, U'_', Tone::DIM);
}

void bat(EffectCanvas &c, EffectInput in) noexcept {
  const auto w = widthFor(c, 9);
  const auto x = position(in.progress, w - 9);

  for (std::int64_t i = 0; i < w; ++i) {
    if (i >= x && i < std::int64_t{x} + 9)
      continue;
    const bool behind = i < x;
    c.put(static_cast<std::int32_t>(i), 0,
          effectHash(static_cast<std::int32_t>(i), 3) > .62 ? (behind ? U'*' : U'.') : U' ',
          behind ? Tone::NORMAL : Tone::DIM);
  }
  c.text(x, 0,
         in.progress >= 1 && in.completion > .4 ? U"\\/^-.-^\\/"
         : (in.frame >> 2) % 2                  ? U"\\/^._.^\\/"
                                                : U"/\\^._.^/\\");
}

void mouse(EffectCanvas &c, EffectInput in) noexcept {
  const auto w = widthFor(c, 10);
  const auto x = position(in.progress, w - 10);
  const auto bite = in.progress < 1 ? 0 : std::min(4, static_cast<int>(std::floor(in.completion * 5 + 1e-9)));

  c.repeat(0, 0, x + bite, U' ', Tone::DIM);
  c.text(x + bite, 0, U"~(_)°>");
  auto cursor = x + bite + 6;
  for (std::int64_t i = std::int64_t{x} + 6; i < std::int64_t{w} - 4; ++i)
    c.put(cursor++, 0, i % 2 ? U'.' : U' ', Tone::DIM);
  c.text(cursor, 0, std::u32string_view{U"[o°]"}.substr(bite), Tone::YELLOW);
}

void crab(EffectCanvas &c, EffectInput in) noexcept {
  const auto w = widthFor(c, 7);
  const auto x = position(in.progress, w - 7);

  c.repeat(0, 0, x, U'.');
  c.text(x, 0,
         in.progress >= 1 ? ((in.frame >> 2) % 2 && in.completion < 1 ? U"\\(;,;)/" : U"V(;,;)V")
                          : ((in.frame >> 3) % 2 ? U"v(;,;)v" : U"V(;,;)V"),
         Tone::RED);
  c.repeat(x + 7, 0, w - 7 - x, U'.', Tone::DIM);
}
} // namespace

bool renderAnimalEffect(EffectCanvas &canvas, ProgressEffectPreset preset, EffectInput input) noexcept {
  switch (preset) {
  case ProgressEffectPreset::ANIMAL_BUNNY:
    bunny(canvas, input);
    return true;
  case ProgressEffectPreset::ANIMAL_WORM:
    worm(canvas, input);
    return true;
  case ProgressEffectPreset::ANIMAL_FROG:
    frog(canvas, input);
    return true;
  case ProgressEffectPreset::ANIMAL_LIZARD:
    lizard(canvas, input);
    return true;
  case ProgressEffectPreset::ANIMAL_SPIDER:
    spider(canvas, input);
    return true;
  case ProgressEffectPreset::ANIMAL_DUCKS:
    ducks(canvas, input);
    return true;
  case ProgressEffectPreset::ANIMAL_SNAIL:
    snail(canvas, input);
    return true;
  case ProgressEffectPreset::ANIMAL_BAT:
    bat(canvas, input);
    return true;
  case ProgressEffectPreset::ANIMAL_MOUSE:
    mouse(canvas, input);
    return true;
  case ProgressEffectPreset::ANIMAL_CRAB:
    crab(canvas, input);
    return true;
  default:
    return false;
  }
}
} // namespace portals::detail
