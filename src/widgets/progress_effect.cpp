// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include "progress_effect_glyphs.hpp"
#include "progress_effect_render.hpp"

#include <array>
#include <bit>
#include <limits>
#include <stdexcept>
#include <vector>

namespace portals::detail {
namespace {
constexpr std::size_t ASCII_FIRST = 32;
constexpr std::size_t ASCII_COUNT = 95;
constexpr std::size_t BRAILLE_COUNT = 256;
constexpr std::size_t GLYPH_COUNT = ASCII_COUNT + BRAILLE_COUNT + EFFECT_EXTRA_GLYPHS.size();

struct EffectAtlas {
  std::array<std::optional<GraphemeText>, GLYPH_COUNT> glyphs;
};

std::optional<std::size_t> glyphIndex(char32_t glyph) noexcept {
  if (glyph >= ASCII_FIRST && glyph < ASCII_FIRST + ASCII_COUNT) {
    return static_cast<std::size_t>(glyph - ASCII_FIRST);
  }
  if (glyph >= 0x2800 && glyph <= 0x28ff) {
    return ASCII_COUNT + static_cast<std::size_t>(glyph - 0x2800);
  }
  const auto found = EFFECT_EXTRA_GLYPHS.find(glyph);
  return found == std::u32string_view::npos ? std::nullopt : std::optional{ASCII_COUNT + BRAILLE_COUNT + found};
}

char32_t glyphCode(std::size_t index) noexcept {
  if (index < ASCII_COUNT)
    return static_cast<char32_t>(ASCII_FIRST + index);
  if (index < ASCII_COUNT + BRAILLE_COUNT)
    return static_cast<char32_t>(0x2800 + index - ASCII_COUNT);
  return EFFECT_EXTRA_GLYPHS[index - ASCII_COUNT - BRAILLE_COUNT];
}

char asciiGlyph(char32_t code) noexcept {
  if (code >= ASCII_FIRST && code < ASCII_FIRST + ASCII_COUNT)
    return static_cast<char>(code);
  if (code >= 0x2800 && code <= 0x28ff) {
    constexpr std::string_view DENSITY = " .:o*O#%@";
    return DENSITY[static_cast<std::size_t>(std::popcount(static_cast<std::uint32_t>(code - 0x2800)))];
  }
  switch (code) {
  case U'─':
  case U'━':
  case U'▁':
  case U'▂':
    return '-';
  case U'│':
  case U'▏':
  case U'▎':
  case U'▌':
    return '|';
  case U'·':
    return '.';
  case U'•':
  case U'●':
  case U'○':
  case U'º':
  case U'°':
    return 'o';
  case U'♥':
  case U'♡':
  case U'◆':
    return '*';
  case U'Ж':
  case U'ж':
    return 'x';
  default:
    return '#';
  }
}

std::string_view utf8(char32_t code, std::array<char, 4> &storage) noexcept {
  if (code <= 0x7f) {
    storage[0] = static_cast<char>(code);
    return {storage.data(), 1};
  }
  if (code <= 0x7ff) {
    storage[0] = static_cast<char>(0xc0 | (code >> 6));
    storage[1] = static_cast<char>(0x80 | (code & 63));
    return {storage.data(), 2};
  }
  if (code <= 0xffff) {
    storage[0] = static_cast<char>(0xe0 | (code >> 12));
    storage[1] = static_cast<char>(0x80 | ((code >> 6) & 63));
    storage[2] = static_cast<char>(0x80 | (code & 63));
    return {storage.data(), 3};
  }
  storage[0] = static_cast<char>(0xf0 | (code >> 18));
  storage[1] = static_cast<char>(0x80 | ((code >> 12) & 63));
  storage[2] = static_cast<char>(0x80 | ((code >> 6) & 63));
  storage[3] = static_cast<char>(0x80 | (code & 63));
  return {storage.data(), 4};
}

std::expected<std::shared_ptr<const EffectAtlas>, TreeError> prepareAtlas(const ProgressEffectOptions &options) {
  auto atlas = std::make_shared<EffectAtlas>();
  TextLimits limits;
  limits.max_input_bytes = 4;
  limits.max_graphemes = 1;
  limits.max_cells = 2;
  for (std::size_t i = 0; i < GLYPH_COUNT; ++i) {
    std::array<char, 4> storage{};
    const auto code = glyphCode(i);
    const char fallback = asciiGlyph(code);
    const auto encoded =
      options.glyphs == PrimitiveGlyphs::ASCII ? std::string_view(&fallback, 1) : utf8(code, storage);
    auto text = GraphemeText::from(encoded, options.widthPolicy, limits);
    if (!text)
      return std::unexpected(TreeError::INVALID_ARGUMENT);
    if (text->measure() != 1) {
      text = GraphemeText::from(std::string_view(&fallback, 1), options.widthPolicy, limits);
      if (!text || text->measure() != 1)
        return std::unexpected(TreeError::INVALID_ARGUMENT);
    }
    atlas->glyphs[i].emplace(std::move(*text));
  }
  return std::shared_ptr<const EffectAtlas>{std::move(atlas)};
}

RgbColor blend(RgbColor foreground, RgbColor background, std::uint8_t intensity) noexcept {
  const auto channel = [&](std::uint8_t a, std::uint8_t b) {
    return static_cast<std::uint8_t>(
      (static_cast<unsigned>(a) * intensity + static_cast<unsigned>(b) * (255 - intensity) + 127) / 255);
  };
  return {channel(foreground.red, background.red), channel(foreground.green, background.green),
          channel(foreground.blue, background.blue)};
}

CellStyle cellStyle(EffectCell cell, CellStyle normal, const ProgressEffectOptions &options,
                    ProgressMode mode) noexcept {
  const auto background = normal.background.value_or(RgbColor{});
  const auto light = static_cast<unsigned>(background.red) * 299 + static_cast<unsigned>(background.green) * 587 +
                       static_cast<unsigned>(background.blue) * 114 >
                     128000;
  auto tone = cell.tone;
  if (mode == ProgressMode::FAILED && tone != EffectTone::DIM)
    tone = EffectTone::RED;
  if (mode == ProgressMode::CANCELLED)
    tone = EffectTone::DIM;
  switch (tone) {
  case EffectTone::NORMAL:
    break;
  case EffectTone::DIM:
    if (normal.foreground && normal.background)
      normal.foreground = blend(*normal.foreground, background, 120);
    break;
  case EffectTone::RED:
    normal.foreground = options.errorColor.value_or(light ? RgbColor{165, 35, 55} : RgbColor{245, 125, 135});
    break;
  case EffectTone::YELLOW:
    normal.foreground = options.warningColor.value_or(light ? RgbColor{140, 90, 0} : RgbColor{245, 210, 105});
    break;
  case EffectTone::GREEN:
    normal.foreground = options.successColor.value_or(light ? RgbColor{15, 110, 60} : RgbColor{125, 220, 155});
    break;
  case EffectTone::BLUE:
    normal.foreground = options.accentColor.value_or(light ? RgbColor{25, 85, 165} : RgbColor{130, 190, 250});
    break;
  }
  if (cell.intensity < 255 && normal.foreground && normal.background)
    normal.foreground = blend(*normal.foreground, background, cell.intensity);
  return normal;
}

bool render(EffectCanvas &canvas, ProgressEffectPreset preset, EffectInput input) noexcept {
  if (preset <= ProgressEffectPreset::LOADING_VOLUME)
    return renderLoadingEffect(canvas, preset, input);
  if (preset <= ProgressEffectPreset::ANIMAL_CRAB)
    return renderAnimalEffect(canvas, preset, input);
  if (preset <= ProgressEffectPreset::BLOOD_VIALS)
    return renderBloodEffect(canvas, preset, input);
  return renderToyEffect(canvas, preset, input);
}
} // namespace

struct ProgressEffectData {
  std::shared_ptr<const EffectAtlas> atlas;
  std::vector<EffectCell> cells = std::vector<EffectCell>(0);
  CellSize viewport{};
  ProgressMode mode{ProgressMode::HIDDEN};
};

struct ProgressEffectAccess {
  static std::expected<void, TreeError> prepare(WidgetTree &tree, Node<ProgressEffect> node,
                                                ProgressEffectPreset preset, ProgressEffectState state,
                                                CellSize viewport) {
    std::expected<void, TreeError> result = std::unexpected(TreeError::WOULD_BLOCK);
    const auto edited = tree.edit(node, [&](ProgressEffect &effect) {
      if (effect.preparing_)
        return;
      struct Guard {
        bool &active;
        explicit Guard(bool &value) : active(value) {
          active = true;
        }
        ~Guard() {
          active = false;
        }
      } guard(effect.preparing_);
      const auto &options = effect.options_;
      if (static_cast<std::size_t>(preset) >= PROGRESS_EFFECT_NAMES.size() || !state.progress.valid() ||
          !std::isfinite(state.completion) || state.completion < 0 || state.completion > 1 || viewport.width < 0 ||
          viewport.height < 0 || options.maxPreparedCells == 0 || options.preferredWidth < 0 ||
          options.preferredHeight < 0 ||
          (options.glyphs != PrimitiveGlyphs::ASCII && options.glyphs != PrimitiveGlyphs::UNICODE_GLYPHS)) {
        result = std::unexpected(TreeError::INVALID_ARGUMENT);
        return;
      }
      const auto area = static_cast<std::uint64_t>(viewport.width) * static_cast<std::uint64_t>(viewport.height);
      if (area > options.maxPreparedCells) {
        result = std::unexpected(TreeError::WOULD_BLOCK);
        return;
      }
      try {
        auto next = std::make_unique<ProgressEffectData>();
        next->viewport = viewport;
        next->mode = state.progress.mode;
        if (area != 0) {
          if (effect.prepared_ && effect.prepared_->atlas)
            next->atlas = effect.prepared_->atlas;
          else {
            auto atlas = prepareAtlas(options);
            if (!atlas) {
              result = std::unexpected(atlas.error());
              return;
            }
            next->atlas = std::move(*atlas);
          }
          next->cells.resize(static_cast<std::size_t>(area));
          if (state.progress.mode != ProgressMode::HIDDEN) {
            EffectCanvas canvas{viewport.width, viewport.height, next->cells};
            const bool terminal = state.progress.mode >= ProgressMode::SUCCEEDED;
            const EffectInput input{state.progress.mode == ProgressMode::SUCCEEDED       ? 1
                                    : state.progress.mode == ProgressMode::INDETERMINATE ? state.progress.phase
                                                                                         : state.progress.value,
                                    state.reducedMotion || terminal ? 0u : state.frame, state.completion};
            if (!render(canvas, preset, input)) {
              result = std::unexpected(TreeError::INVALID_ARGUMENT);
              return;
            }
            for (const auto cell : next->cells) {
              if (!glyphIndex(cell.glyph)) {
                result = std::unexpected(TreeError::INVALID_ARGUMENT);
                return;
              }
            }
          }
        }
        effect.prepared_.swap(next);
        result = {};
      } catch (const std::bad_alloc &) {
        result = std::unexpected(TreeError::NO_MEMORY);
      } catch (const std::length_error &) {
        result = std::unexpected(TreeError::INVALID_ARGUMENT);
      }
    });
    if (!edited)
      return edited;
    return result ? tree.invalidate(node, Invalidation::PAINT) : result;
  }
};
} // namespace portals::detail

namespace portals {
std::optional<ProgressEffectPreset> progressEffectPreset(std::string_view name) noexcept {
  const auto found = std::ranges::find(PROGRESS_EFFECT_NAMES, name);
  if (found == PROGRESS_EFFECT_NAMES.end())
    return std::nullopt;
  return static_cast<ProgressEffectPreset>(found - PROGRESS_EFFECT_NAMES.begin());
}

ProgressEffect::ProgressEffect(ProgressEffectOptions options, SizePolicy policy)
    : SizedWidget(policy), options_(options) {
}

ProgressEffect::~ProgressEffect() = default;

std::expected<CellSize, TreeError> ProgressEffect::measure(CellSize) {
  if (options_.preferredWidth < 0 || options_.preferredHeight < 0 || options_.maxPreparedCells == 0)
    return std::unexpected(TreeError::INVALID_ARGUMENT);
  return CellSize{options_.preferredWidth, options_.preferredHeight};
}

std::expected<void, TreeError> ProgressEffect::arrange(CellRect local) {
  if (local.size().width < 0 || local.size().height < 0)
    return std::unexpected(TreeError::INVALID_GEOMETRY);
  arranged_ = local.size();
  return {};
}

std::expected<void, TreeError> ProgressEffect::paint(PaintContext &context) {
  if (!prepared_)
    return std::unexpected(TreeError::WOULD_BLOCK);
  if (arranged_ != prepared_->viewport)
    return std::unexpected(TreeError::INVALID_GEOMETRY);
  const auto bounds = CellRect::from({}, arranged_);
  if (!bounds)
    return std::unexpected(TreeError::INVALID_GEOMETRY);
  const auto normal = computedStyle() ? computedStyle()->normal : options_.background;
  const RenderCommand clear = FillCommand{*bounds, *bounds, normal};
  auto result = context.submit(std::span(&clear, 1));
  if (!result || prepared_->cells.empty())
    return result;
  for (std::int32_t y = 0; y < arranged_.height; ++y) {
    for (std::int32_t x = 0; x < arranged_.width; ++x) {
      const auto cell = prepared_->cells[static_cast<std::size_t>(y) * static_cast<std::size_t>(arranged_.width) +
                                         static_cast<std::size_t>(x)];
      if (cell.glyph == U' ')
        continue;
      const auto index = detail::glyphIndex(cell.glyph);
      const auto &glyph = *prepared_->atlas->glyphs[*index];
      const RenderCommand command =
        TextCommand{{x, y}, glyph, *bounds, detail::cellStyle(cell, normal, options_, prepared_->mode)};
      result = context.submit(std::span(&command, 1));
      if (!result)
        return result;
    }
  }
  return {};
}

ComputedStyle ProgressEffect::styleDefaults() const {
  ComputedStyle style;
  style.normal = options_.background;
  return style;
}

std::optional<CellSize> ProgressEffect::preparedSize() const noexcept {
  return prepared_ ? std::optional{prepared_->viewport} : std::nullopt;
}

std::expected<void, TreeError> prepareProgressEffect(WidgetTree &tree, Node<ProgressEffect> node,
                                                     ProgressEffectPreset preset, ProgressEffectState state,
                                                     CellSize viewport) {
  return detail::ProgressEffectAccess::prepare(tree, node, preset, state, viewport);
}
} // namespace portals
