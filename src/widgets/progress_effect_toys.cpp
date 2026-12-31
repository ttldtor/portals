// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
// Adapted from cli-kit toys.js, Copyright (c) 2026 Ben Gordon, MIT;
// see vendor/cli-kit/LICENSE.txt.
#include "progress_effect_render.hpp"
#include <array>
#include <cmath>
#include <numbers>
#include <string_view>

namespace portals::detail {
namespace {
constexpr int WIDTH = 44, HEIGHT = 8, COLUMNS = 22, ROWS = 2;
constexpr double PI = std::numbers::pi_v<double>, TAU = 2 * PI;
constexpr std::array<int, 5> CENTERS{6, 14, 22, 30, 38};
constexpr std::array<std::array<unsigned, 4>, 2> BITS{{{{1, 2, 4, 64}}, {{8, 16, 32, 128}}}};

enum Layer {
  BRIGHT,
  DIM,
  RED,
  YELLOW,
  GREEN,
  BLUE,
  LAYER_COUNT
};

int roundJs(double x) noexcept {
  return static_cast<int>(std::floor(x + .5));
}

double clamp01(double x) noexcept {
  return std::clamp(x, 0.0, 1.0);
}

double ease(double x) noexcept {
  x = clamp01(x);
  return x * x * (3 - 2 * x);
}

struct Strip {
  std::array<std::array<std::uint8_t, COLUMNS * ROWS>, LAYER_COUNT> layers{};

  void set(Layer layer, double dx, double dy) noexcept {
    const int x = roundJs(dx), y = roundJs(dy);
    if (x >= 0 && x < WIDTH && y >= 0 && y < HEIGHT)
      layers[layer][(y / 4) * COLUMNS + x / 2] |= BITS[x % 2][y % 4];
  }

  void line(Layer layer, double x0, double y0, double x1, double y1) noexcept {
    const int n = std::max(1, static_cast<int>(std::ceil(std::max(std::abs(x1 - x0), std::abs(y1 - y0)))));
    for (int i = 0; i <= n; ++i)
      set(layer, x0 + (x1 - x0) * i / n, y0 + (y1 - y0) * i / n);
  }

  void fill(Layer layer, double cx, double cy, double radius) noexcept {
    for (int y = static_cast<int>(std::floor(cy - radius)); y <= std::ceil(cy + radius); ++y)
      for (int x = static_cast<int>(std::floor(cx - radius)); x <= std::ceil(cx + radius); ++x)
        if ((x - cx) * (x - cx) + (y - cy) * (y - cy) <= radius * radius + .3)
          set(layer, x, y);
  }

  template <std::size_t N>
  void art(Layer layer, int x, const std::array<std::string_view, N> &rows, int startY = 0) noexcept {
    for (std::size_t y = 0; y < N; ++y)
      for (std::size_t i = 0; i < rows[y].size(); ++i)
        if (rows[y][i] == '#')
          set(layer, x + static_cast<int>(i), startY + static_cast<int>(y));
  }
};

constexpr std::array<std::string_view, 8> SLEIGH{"##...........", ".##..........", ".##.......##.", ".###.....##..",
                                                 ".##########..", "..########...", "...#....#...#", ".###########."};
constexpr std::array<std::string_view, 7> TRAIN{
  "...........................####....#.", "...........................####....#.",
  "...........................####....#.", "#######..#######..#######..####.#####",
  "#######..#######..#######..##########", "#####################################",
  "##...##..##...##..##...##...##.##.##."};
constexpr std::array<std::string_view, 6> DEER{".....#.#.", "......#..", "......##.",
                                               "#.....#..", ".######..", ".######.."};
constexpr std::array<std::array<std::string_view, 2>, 3> LEGS{
  {{{".#....#..", ".#....#.."}}, {{".#....#..", "#......#."}}, {{".#....#..", "..#..#..."}}}};

struct CaneCell {
  int index;
  unsigned dots;
};

constexpr std::array<CaneCell, 25> CANE{{{23, 246}, {24, 246}, {25, 246}, {26, 246}, {27, 246}, {28, 246}, {29, 246},
                                         {30, 246}, {31, 246}, {32, 246}, {33, 246}, {34, 246}, {35, 246}, {36, 246},
                                         {37, 246}, {38, 246}, {39, 246}, {40, 246}, {41, 246}, {42, 126}, {43, 15},
                                         {21, 198}, {20, 183}, {19, 126}, {18, 240}}};

void jinglebells(Strip &c, EffectInput in) noexcept {
  const double th = .7 * (1 - ease(in.completion)) * std::sin(in.frame / 30.0 * TAU / 1.2);
  c.line(DIM, 10, 0, 34, 0);
  for (int i = 0; i < 5; ++i) {
    const int x = 14 + 4 * i;
    const double a = (i == 0 && th < 0) || (i == 4 && th > 0) ? th : 0;
    const double bx = x + 5.5 * std::sin(a), by = 5.5 * std::cos(a);
    c.line(DIM, x, 1, bx, by - 2);
    c.fill(BRIGHT, bx, by, 1.5);
  }
}

void sleigh(Strip &c, double p) noexcept {
  const int x = roundJs(31 * ease(p));
  for (int i = 0; i < x; i += 2)
    c.set(DIM, i, 7);
  c.art(BRIGHT, x, SLEIGH);
}

void toytrain(Strip &c, EffectInput in) noexcept {
  const int x = roundJs(-27 + 34 * in.progress);
  for (int i = 0; i < 44; i += 2)
    if (i < x - 1 || i > x + 37)
      c.set(DIM, i, 7);
  c.art(BRIGHT, x, TRAIN);
  for (int k = 0; k < 3; ++k) {
    const int px = x + 24 - 7 * k - static_cast<int>((in.frame / 5) % 7);
    if (k >= 3 * in.completion && px >= 0) {
      c.set(BRIGHT, px, 0);
      if (k < 2)
        c.set(BRIGHT, px + 1, 0);
    }
  }
}

void trees(Strip &c, double p) noexcept {
  constexpr std::array<int, 7> WIDTHS{1, 3, 5, 3, 5, 7, 1};
  for (int k = 0; k < 5; ++k) {
    const int cx = CENTERS[k];
    const double q = clamp01(p * 5 - k);
    if (q == 0) {
      for (int dx : {-3, -1, 1, 3})
        c.set(DIM, cx + dx, 7);
      continue;
    }
    const int n = std::max(1, roundJs(q * 7));
    for (int j = 0; j < 7; ++j)
      if (j >= 7 - n)
        for (int x = 0; x < WIDTHS[j]; ++x)
          c.set(BRIGHT, cx - WIDTHS[j] / 2 + x, j + 1);
    if (q >= 1)
      c.set(BRIGHT, cx, 0);
  }
}

void candycane(Strip &c, EffectInput in) noexcept {
  const int n = roundJs(in.progress * CANE.size());
  const auto turn = in.progress < 1 ? in.frame / 10 : 0;
  for (std::size_t i = 0; i < CANE.size(); ++i) {
    const Layer layer = static_cast<int>(i) >= n ? DIM : ((i + turn) % 2 ? RED : BRIGHT);
    c.layers[layer][CANE[i].index] |= CANE[i].dots;
  }
}

int snowTop(int x, int w) noexcept {
  return 8 - std::min(roundJs(3.6 + 1.3 * std::sin(x * .45) + .5 * std::sin(x * 1.3 + 1)), w - x);
}

void snowfall(Strip &c, EffectInput in) noexcept {
  const double t = in.frame / 30.0;
  const int w = roundJs(in.progress * 44);
  for (int x = 0; x < w; ++x)
    for (int y = snowTop(x, w); y < 8; ++y)
      c.set(BRIGHT, x, y);
  for (int i = 0; i < 16; ++i) {
    const int x = (i * 7 + 3) % 44 + roundJs(std::sin(t * 1.3 + i));
    const int y = static_cast<int>(std::floor(std::fmod(t * (3 + i % 3) + i * 2.7, 10))) - 1;
    if (y < 9 * in.completion - 1 || x < 0 || x > 43 || (x < w && y >= snowTop(x, w) - 1))
      continue;
    c.set(BRIGHT, x, y);
  }
}

void slinky(Strip &c, EffectInput in) noexcept {
  const double r = 1 - ease(in.completion);
  // The original samples 601 points to retain its ten densely curved coils.
  for (int i = 0; i <= 600; ++i) {
    const double s = i / 600.0;
    c.set(BRIGHT, 1.5 + s * 41 + 2.4 * r * std::sin(TAU * (s * 2.5 - in.frame / 30.0 / 1.2)) * std::sin(PI * s),
          3.5 + 3.4 * std::sin(TAU * 10 * s));
  }
}

void reindeer(Strip &c, double p) noexcept {
  for (int k = 0; k < 4; ++k) {
    const double back = std::max(0.0, (k + 1) / 4.0 - p) * 136;
    const int x = roundJs(34 - 11 * k - back);
    if (x < -8)
      continue;
    c.art(BRIGHT, x, DEER);
    c.art(BRIGHT, x, LEGS[back > 0 ? 1 + (static_cast<int>(std::floor(back / 3)) & 1) : 0], 6);
    c.set(k == 0 && back <= 0 ? RED : BRIGHT, x + 8, 2);
  }
}

void fidget(Strip &c, double p) noexcept {
  const double a0 = -PI / 2 - 40.5 + (p < 1 ? 81 * (p - p * p / 2) : 40.5);
  for (int i = 0; i < 5; ++i) {
    const int cx = CENTERS[i];
    for (int k = 0; k < 3; ++k) {
      const double a = (i % 2 ? -1 : 1) * a0 + k * TAU / 3;
      c.fill(BRIGHT, cx + 2.9 * std::cos(a), 3.5 + 2.9 * std::sin(a), .8);
    }
    c.set(BRIGHT, cx, 3);
    c.set(BRIGHT, cx, 4);
  }
}

void presents(Strip &c, double p) noexcept {
  for (int k = 0; k < 5; ++k) {
    const int cx = CENTERS[k];
    const double q = clamp01(p * 5 - k);
    if (q == 0) {
      for (int dx : {-3, -1, 1, 3})
        c.set(DIM, cx + dx, 7);
      continue;
    }
    const int off = -roundJs(std::max(0.0, 1 - q / .7) * 5);
    for (int x = -3; x <= 3; ++x) {
      c.set(BRIGHT, cx + x, 3 + off);
      if (x)
        for (int y = 4; y < 8; ++y)
          c.set(BRIGHT, cx + x, y + off);
    }
    if (q >= 1) {
      c.set(BRIGHT, cx - 1, 1);
      c.set(BRIGHT, cx + 1, 1);
      c.set(BRIGHT, cx, 2);
    }
  }
}

// Compress all source dots into the available dot grid. Tiny surfaces lose detail
// and may combine distant colors; no source region is discarded.
void publish(const Strip &source, EffectCanvas &canvas) noexcept {
  const int cols = std::min(canvas.width, COLUMNS), rows = std::min(canvas.height, ROWS);
  if (cols <= 0 || rows <= 0)
    return;
  Strip scaled;
  for (int layer = 0; layer < LAYER_COUNT; ++layer)
    for (int y = 0; y < HEIGHT; ++y)
      for (int x = 0; x < WIDTH; ++x) {
        const auto mask = BITS[x % 2][y % 4];
        if (source.layers[layer][(y / 4) * COLUMNS + x / 2] & mask)
          scaled.set(static_cast<Layer>(layer), x * (cols * 2) / WIDTH, y * (rows * 4) / HEIGHT);
      }
  constexpr std::array<EffectTone, LAYER_COUNT> TONES{EffectTone::NORMAL, EffectTone::DIM,   EffectTone::RED,
                                                      EffectTone::YELLOW, EffectTone::GREEN, EffectTone::BLUE};
  const int left = (canvas.width - cols) / 2, top = (canvas.height - rows) / 2;
  for (int y = 0; y < rows; ++y)
    for (int x = 0; x < cols; ++x) {
      const int index = y * COLUMNS + x;
      unsigned dots = 0;
      EffectTone tone = EffectTone::NORMAL;
      for (int layer = RED; layer <= BLUE; ++layer)
        if (!dots && scaled.layers[layer][index]) {
          dots = scaled.layers[layer][index];
          tone = TONES[layer];
        }
      if (!dots) {
        dots = scaled.layers[BRIGHT][index] | scaled.layers[DIM][index];
        if (!scaled.layers[BRIGHT][index] && dots)
          tone = EffectTone::DIM;
      }
      canvas.put(left + x, top + y, static_cast<char32_t>(0x2800 + dots), tone);
    }
}
} // namespace

bool renderToyEffect(EffectCanvas &canvas, ProgressEffectPreset preset, EffectInput input) noexcept {
  Strip strip;
  input.progress = clamp01(input.progress);
  switch (preset) {
  case ProgressEffectPreset::TOY_JINGLEBELLS:
    jinglebells(strip, input);
    break;
  case ProgressEffectPreset::TOY_SLEIGH:
    sleigh(strip, input.progress);
    break;
  case ProgressEffectPreset::TOY_TOYTRAIN:
    toytrain(strip, input);
    break;
  case ProgressEffectPreset::TOY_TREES:
    trees(strip, input.progress);
    break;
  case ProgressEffectPreset::TOY_CANDYCANE:
    candycane(strip, input);
    break;
  case ProgressEffectPreset::TOY_SNOWFALL:
    snowfall(strip, input);
    break;
  case ProgressEffectPreset::TOY_SLINKY:
    slinky(strip, input);
    break;
  case ProgressEffectPreset::TOY_REINDEER:
    reindeer(strip, input.progress);
    break;
  case ProgressEffectPreset::TOY_FIDGET:
    fidget(strip, input.progress);
    break;
  case ProgressEffectPreset::TOY_PRESENTS:
    presents(strip, input.progress);
    break;
  default:
    return false;
  }
  publish(strip, canvas);
  return true;
}
} // namespace portals::detail
