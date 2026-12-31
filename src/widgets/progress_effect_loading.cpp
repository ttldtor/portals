// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
// Adapted from cli-kit bars.js, Copyright (c) 2026 Ben Gordon, MIT; see vendor/cli-kit/LICENSE.txt.
#include "progress_effect_render.hpp"
#include <array>
#include <numbers>
#include <ranges>

namespace portals::detail {
namespace {
using Tone = EffectTone;
constexpr auto TAU = 2 * std::numbers::pi;
constexpr std::u32string_view LEVELS = U"▁▂▃▄▅▆▇█";

int rounded(double value) noexcept {
  return static_cast<int>(std::floor(value + .5));
}

int boundedLevel(double value) noexcept {
  return std::clamp(rounded(value), 0, 7);
}

void smooth(EffectCanvas &c, EffectInput s) noexcept {
  const auto units = static_cast<std::int64_t>(std::floor(s.progress * c.width * 8 + .5));
  const auto full = static_cast<int>(units / 8), part = static_cast<int>(units % 8);
  c.repeat(0, 0, full, U'█');
  if (part && full < c.width)
    c.put(full, 0, U" ▏▎▍▌▋▊▉"[static_cast<std::size_t>(part)]);
  c.repeat(full + (part ? 1 : 0), 0, c.width - full - (part ? 1 : 0), U'·', Tone::DIM);
}

void fade(EffectCanvas &c, EffectInput s) noexcept {
  const auto front = s.progress * (static_cast<double>(c.width) + 3);
  for (int i = 0; i < c.width; ++i) {
    const auto distance = front - i;
    c.put(i, 0,
          s.progress >= 1 || distance >= 4 ? U'█'
          : distance >= 3                  ? U'▓'
          : distance >= 2                  ? U'▒'
          : distance >= 1                  ? U'░'
                                           : U'·',
          distance >= 1 || s.progress >= 1 ? Tone::NORMAL : Tone::DIM);
  }
}

void water(EffectCanvas &c, EffectInput s) noexcept {
  const auto amplitude = 1.7 * std::min(1., s.progress * 5) * std::min(1., (1 - s.progress) * 4);
  for (int i = 0; i < c.width; ++i) {
    const auto value = s.progress * 7 + 1 + amplitude * std::sin(i * .62 - (s.frame % 40) * TAU / 40) +
                       amplitude * .5 * std::sin(i * .29 + (s.frame % 60) * TAU / 60);
    c.put(i, 0, LEVELS[static_cast<std::size_t>(boundedLevel(value - 1))]);
  }
}

void bricks(EffectCanvas &c, EffectInput s) noexcept {
  const auto count = c.width / 2;
  const auto phase = s.progress * count;
  const auto full = std::min(count, static_cast<int>(std::floor(phase)));
  for (int i = 0; i < full; ++i)
    c.text(i * 2, 0, U"█▌");
  if (full < count) {
    const auto from = 2 * count - 2;
    const auto motion = std::min(1., (phase - full) * 1.25);
    const auto at = rounded(from + (2. * full - from) * motion * motion);
    c.text(at, 0, U"█▌");
  }
}

void snake(EffectCanvas &c, EffectInput s) noexcept {
  const auto front = std::min(c.width - 1, static_cast<int>(std::floor(s.progress * c.width)));
  for (int i = 0; i < c.width; ++i)
    c.put(i, 0,
          i < front    ? ((static_cast<std::uint32_t>(i) + s.frame / 9) % 2 ? U'~' : U'-')
          : i == front ? U'@'
          : i % 3 == 2 ? U'•'
                       : U' ',
          i <= front ? Tone::NORMAL : Tone::DIM);
}

void train(EffectCanvas &c, EffectInput s) noexcept {
  const auto filled = rounded(s.progress * c.width);
  const auto carriage = s.frame / 9 % 2 ? U"[oo]-" : U"[••]-";
  // Repeat the carriage logically, rather than truncating the reference's twelve-car backing string.
  for (int i = 0; i < filled; ++i) {
    const auto fromEnd = filled - i;
    c.put(i, 0,
          fromEnd <= 4 ? U"[##>"[static_cast<std::size_t>(4 - fromEnd)]
                       : carriage[static_cast<std::size_t>((5 - ((fromEnd - 4) % 5)) % 5)]);
  }
  c.repeat(filled, 0, c.width - filled, U'─', Tone::DIM);
}

void domino(EffectCanvas &c, EffectInput s) noexcept {
  const auto front = static_cast<int>(std::floor(s.progress * (static_cast<double>(c.width) + 2)));
  const auto down = std::max(0, front - 2), lean = std::min(c.width, front) - down;
  c.repeat(0, 0, down, U'▁');
  c.repeat(down, 0, lean, U'/');
  c.repeat(down + lean, 0, c.width - down - lean, U'|', Tone::DIM);
}

void zipper(EffectCanvas &c, EffectInput s) noexcept {
  const auto front = static_cast<int>(std::floor(s.progress * c.width));
  c.repeat(0, 0, front, U'╪');
  if (front < c.width)
    c.put(front, 0, U'◆');
  c.repeat(front + 1, 0, c.width - front - 1, U':', Tone::DIM);
}

void mower(EffectCanvas &c, EffectInput s) noexcept {
  const auto front = static_cast<int>(std::floor(s.progress * c.width));
  const auto length = std::min(4, front), start = front - length;
  c.repeat(0, 0, start, U'.');
  if (start > 0)
    c.put(start - 1, 0, s.progress < 1 && (s.frame >> 2) % 2 ? U'\'' : U'.');
  const auto body = s.progress >= 1 ? U"...." : U"\\o=o";
  c.text(start, 0, std::u32string_view(body).substr(static_cast<std::size_t>(4 - length)));
  c.repeat(front, 0, c.width - front, U'"', Tone::DIM);
}

void lights(EffectCanvas &c, EffectInput s) noexcept {
  const auto count = c.width / 2, filled = static_cast<int>(std::floor(s.progress * count + 1e-9));
  for (int i = 0; i < count; ++i) {
    c.put(2 * i, 0, U'─', Tone::DIM);
    const bool twinkle = s.completion > 0 && (static_cast<std::uint32_t>(i) + (s.frame >> 2)) % 3 == 0;
    c.put(2 * i + 1, 0, i < filled && !twinkle ? U'●' : U'○', i < filled ? Tone::NORMAL : Tone::DIM);
  }
}

void fuse(EffectCanvas &c, EffectInput s) noexcept {
  if (s.progress >= 1) {
    const std::u32string_view message = s.completion < .18   ? U"*"
                                        : s.completion < .34 ? U"* *"
                                        : s.completion < .5  ? U"*  ·  *"
                                                             : U"*  · boom ·  *";
    c.text((c.width - static_cast<int>(message.size())) / 2, 0, message);
    return;
  }
  const auto front = static_cast<int>(std::floor(s.progress * (c.width - 1)));
  c.put(front, 0, U"*+x+"[(s.frame >> 1) % 4]);
  c.repeat(front + 1, 0, c.width - front - 2, U'─', Tone::DIM);
  c.put(c.width - 1, 0, U'●');
}

void almost(EffectCanvas &c, EffectInput s) noexcept {
  constexpr std::u32string_view MESSAGE = U"i said i was almost there.";
  const auto front = rounded(s.progress * c.width);
  for (int i = 0; i < front; ++i)
    c.put(i, 0, static_cast<std::size_t>(i) < MESSAGE.size() ? MESSAGE[static_cast<std::size_t>(i)] : U' ');
  if (front < c.width)
    c.put(front, 0, U'█');
  c.repeat(front + 1, 0, c.width - front - 1, U'·', Tone::DIM);
}

void pacman(EffectCanvas &c, EffectInput s) noexcept {
  const auto front = std::min(c.width - 1, static_cast<int>(std::floor(s.progress * c.width)));
  c.repeat(0, 0, front, U'-', Tone::DIM);
  c.put(front, 0, s.progress >= 1 || (s.frame >> 2) % 2 ? U'C' : U'c');
  for (int i = front + 1; i < c.width; ++i)
    c.put(i, 0, i % 3 == 1 ? U'•' : U' ');
}

void classic(EffectCanvas &c, EffectInput s) noexcept {
  const auto inner = std::max(0, c.width - 2), front = rounded(s.progress * inner);
  c.put(0, 0, U'[');
  c.repeat(1, 0, front, U'#');
  c.repeat(front + 1, 0, inner - front, U'-', Tone::DIM);
  if (c.width > 1)
    c.put(c.width - 1, 0, U']');
}

void pong(EffectCanvas &c, EffectInput s) noexcept {
  const auto front = static_cast<int>(std::floor(s.progress * (c.width - 1))), room = c.width - 1 - front;
  c.repeat(0, 0, front, U'█');
  c.put(c.width - 1, 0, U'|');
  if (room < 1)
    return;
  const auto span = std::max(1, room - 1);
  const auto phase = std::fmod(static_cast<double>(s.frame) * .55, 2. * span);
  const auto ball = std::min(room - 1, rounded(phase < span ? phase : 2. * span - phase));
  c.put(front + ball, 0, U'o');
}

void decode(EffectCanvas &c, EffectInput s) noexcept {
  constexpr std::u32string_view MESSAGE = U"worth every second of it..", NOISE = U"#%&$?!/<>*+=";
  const auto front = static_cast<int>(std::floor(s.progress * c.width));
  for (int i = 0; i < c.width; ++i)
    c.put(i, 0,
          i < front ? (static_cast<std::size_t>(i) < MESSAGE.size() ? MESSAGE[static_cast<std::size_t>(i)] : U'.')
                    : NOISE[std::min(NOISE.size() - 1,
                                     static_cast<std::size_t>(std::floor(effectHash(i, s.frame >> 1) * NOISE.size())))],
          i < front ? Tone::NORMAL : Tone::DIM);
}

void fish(EffectCanvas &c, EffectInput s) noexcept {
  const auto front = rounded(s.progress * c.width);
  const std::u32string_view body = (s.frame >> 3) % 2 ? U"><(((º>" : U">-(((º>";
  const auto length = std::min(front, static_cast<int>(body.size())), start = front - length;
  for (int i = 0; i < c.width; ++i)
    if (i < start || i >= front)
      c.put(i, 0, (static_cast<std::uint32_t>(i) + (s.frame >> 2)) % 6 < 3 ? U'~' : U'-', Tone::DIM);
  c.text(start, 0, body.substr(body.size() - static_cast<std::size_t>(length)));
}

void hearts(EffectCanvas &c, EffectInput s) noexcept {
  const auto count = c.width / 2, filled = static_cast<int>(std::floor(s.progress * count + 1e-6));
  for (int i = 0; i < count; ++i)
    c.put(2 * i, 0, i < filled ? U'♥' : U'♡', i < filled ? Tone::NORMAL : Tone::DIM);
}

void barcode(EffectCanvas &c, EffectInput s) noexcept {
  constexpr std::u32string_view CODE = U"▌▏█▌▎▌▏██▌▏▎█▌▌▏█▎▌██▏▌▎█▌";
  const auto front = static_cast<int>(std::floor(s.progress * c.width));
  const auto scan =
    s.completion > .1 && s.completion < .75 ? static_cast<int>(std::floor((s.completion - .1) / .65 * c.width)) : -1;
  for (int i = 0; i < c.width; ++i)
    c.put(i, 0,
          i == scan   ? U'│'
          : i < front ? CODE[static_cast<std::size_t>(i) % 26]
                      : U'·',
          i == scan   ? Tone::RED
          : i < front ? Tone::NORMAL
                      : Tone::DIM);
}

void battery(EffectCanvas &c, EffectInput s) noexcept {
  const auto count = std::max(0, (c.width - 2) / 3), filled = static_cast<int>(std::floor(s.progress * count + 1e-6));
  c.put(0, 0, U'[');
  for (int i = 0; i < count; ++i) {
    const auto active = i < filled || (i == filled && (s.frame >> 3) % 2);
    c.repeat(1 + 3 * i, 0, 2, active ? U'█' : U'░', active ? Tone::NORMAL : Tone::DIM);
  }
  const auto close = std::max(1, 3 * count);
  c.put(close, 0, U']');
  c.put(close + 1, 0, U'▪');
}

void disco(EffectCanvas &c, EffectInput s) noexcept {
  const auto front = rounded(s.progress * c.width);
  for (int i = 0; i < c.width; ++i) {
    const auto value =
      (std::sin((s.frame % 20) * TAU / 20 + i * 1.9) + std::sin((s.frame % 30) * TAU / 30 + i * .8) + 2) / 4;
    c.put(i, 0,
          i < front ? LEVELS[static_cast<std::size_t>(std::min(7, static_cast<int>(std::floor(value * 8))))] : U'▁',
          i < front ? Tone::NORMAL : Tone::DIM);
  }
}

void bowling(EffectCanvas &c, EffectInput s) noexcept {
  if (c.width < 10) {
    const auto front = rounded(s.progress * (c.width - 1));
    c.put(front, 0, s.progress < 1 ? U'●' : U'*');
    return;
  }
  const auto lane = c.width - 5;
  if (s.progress >= 1) {
    if (s.completion < .45) {
      c.repeat(0, 0, lane, U'_', Tone::DIM);
      c.text(lane, 0, s.completion < .15 ? U"\\/i\\/" : s.completion < .3 ? U"_\\_/_" : U"_____");
    } else {
      c.repeat(0, 0, c.width, U'_', Tone::DIM);
      c.text((c.width - 9) / 2, 0, U" strike! ");
    }
    return;
  }
  const auto front = std::min(lane - 1, static_cast<int>(std::floor(s.progress * lane)));
  c.repeat(0, 0, lane, U'_', Tone::DIM);
  c.put(front, 0, U'●');
  c.text(lane, 0, U"iiiii");
}

void popcorn(EffectCanvas &c, EffectInput s) noexcept {
  const auto filled = static_cast<int>(std::floor(s.progress * c.width + 1e-6));
  auto row = c.cells.first(static_cast<std::size_t>(c.width));
  for (std::size_t i = 0; i < row.size(); ++i)
    row[i].sourceIndex = static_cast<std::uint32_t>(i);
  std::ranges::sort(row, [](const EffectCell &a, const EffectCell &b) {
    const auto ah = effectHash(static_cast<int>(a.sourceIndex), 4), bh = effectHash(static_cast<int>(b.sourceIndex), 4);
    return ah == bh ? a.sourceIndex < b.sourceIndex : ah < bh;
  });
  for (std::size_t rank = 0; rank < row.size(); ++rank) {
    auto &cell = row[rank];
    cell.glyph = rank >= static_cast<std::size_t>(filled)                         ? U'.'
                 : s.progress < 1 && rank + 1 == static_cast<std::size_t>(filled) ? U'*'
                 : effectHash(static_cast<int>(cell.sourceIndex), 9) > .5         ? U'O'
                                                                                  : U'o';
    cell.tone = rank < static_cast<std::size_t>(filled) ? Tone::NORMAL : Tone::DIM;
  }
  std::ranges::sort(row, {}, &EffectCell::sourceIndex);
}

void volume(EffectCanvas &c, EffectInput s) noexcept {
  const auto front = rounded(s.progress * c.width);
  for (int i = 0; i < c.width; ++i)
    c.put(
      i, 0,
      LEVELS[static_cast<std::size_t>(std::min(7, static_cast<int>(std::floor(static_cast<double>(i) / c.width * 8))))],
      i < front ? Tone::NORMAL : Tone::DIM);
}
} // namespace

bool renderLoadingEffect(EffectCanvas &canvas, ProgressEffectPreset preset, EffectInput input) noexcept {
  switch (preset) {
  case ProgressEffectPreset::LOADING_SMOOTH:
    smooth(canvas, input);
    break;
  case ProgressEffectPreset::LOADING_FADE:
    fade(canvas, input);
    break;
  case ProgressEffectPreset::LOADING_WATER:
    water(canvas, input);
    break;
  case ProgressEffectPreset::LOADING_BRICKS:
    bricks(canvas, input);
    break;
  case ProgressEffectPreset::LOADING_SNAKE:
    snake(canvas, input);
    break;
  case ProgressEffectPreset::LOADING_TRAIN:
    train(canvas, input);
    break;
  case ProgressEffectPreset::LOADING_DOMINO:
    domino(canvas, input);
    break;
  case ProgressEffectPreset::LOADING_ZIP:
    zipper(canvas, input);
    break;
  case ProgressEffectPreset::LOADING_MOW:
    mower(canvas, input);
    break;
  case ProgressEffectPreset::LOADING_LIGHTS:
    lights(canvas, input);
    break;
  case ProgressEffectPreset::LOADING_FUSE:
    fuse(canvas, input);
    break;
  case ProgressEffectPreset::LOADING_ALMOST:
    almost(canvas, input);
    break;
  case ProgressEffectPreset::LOADING_PACMAN:
    pacman(canvas, input);
    break;
  case ProgressEffectPreset::LOADING_CLASSIC:
    classic(canvas, input);
    break;
  case ProgressEffectPreset::LOADING_PONG:
    pong(canvas, input);
    break;
  case ProgressEffectPreset::LOADING_DECODE:
    decode(canvas, input);
    break;
  case ProgressEffectPreset::LOADING_FISH:
    fish(canvas, input);
    break;
  case ProgressEffectPreset::LOADING_HEARTS:
    hearts(canvas, input);
    break;
  case ProgressEffectPreset::LOADING_BARCODE:
    barcode(canvas, input);
    break;
  case ProgressEffectPreset::LOADING_BATTERY:
    battery(canvas, input);
    break;
  case ProgressEffectPreset::LOADING_DISCO:
    disco(canvas, input);
    break;
  case ProgressEffectPreset::LOADING_BOWLING:
    bowling(canvas, input);
    break;
  case ProgressEffectPreset::LOADING_POPCORN:
    popcorn(canvas, input);
    break;
  case ProgressEffectPreset::LOADING_VOLUME:
    volume(canvas, input);
    break;
  default:
    return false;
  }
  return true;
}
} // namespace portals::detail
