// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/shadow_texture.hpp>

#include <array>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <new>
#include <string>
#include <type_traits>
#include <utility>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#else
#  include <unistd.h>
#endif

namespace {
const char *diagnostic_phase = "startup";
const char *diagnostic_scenario = "none";
std::size_t diagnostic_budget{};

void writeDiagnostic(const char *text, std::size_t length) noexcept {
#ifdef _WIN32
  DWORD written{};
  WriteFile(GetStdHandle(STD_ERROR_HANDLE), text, static_cast<DWORD>(length), &written, nullptr);
#else
  const auto written = ::write(STDERR_FILENO, text, length);
  (void)written;
#endif
}

void writeDiagnostic(const char *text) noexcept {
  std::size_t length{};

  while (text[length] != '\0') {
    ++length;
  }

  writeDiagnostic(text, length);
}

[[noreturn]] void terminateDiagnostic() noexcept {
  writeDiagnostic("Shadow texture: terminate; phase=");
  writeDiagnostic(diagnostic_phase);
  writeDiagnostic("; scenario=");
  writeDiagnostic(diagnostic_scenario);
  writeDiagnostic("; budget=");

  char digits[3 * sizeof(std::size_t)]{};
  std::size_t position = sizeof(digits);
  auto value = diagnostic_budget;

  do {
    digits[--position] = static_cast<char>('0' + value % 10);
    value /= 10;
  } while (value != 0);

  writeDiagnostic(digits + position, sizeof(digits) - position);
  writeDiagnostic("\n");
  std::_Exit(EXIT_FAILURE);
}

bool fail_next_allocation{};
std::ptrdiff_t allocation_budget{-1};
bool count_allocations{};
std::size_t allocation_count{};
} // namespace

void *operator new(std::size_t bytes) {
  if (count_allocations) {
    ++allocation_count;
  }

  if (allocation_budget == 0) {
    throw std::bad_alloc{};
  }

  if (allocation_budget > 0) {
    --allocation_budget;
  }
  if (fail_next_allocation) {
    fail_next_allocation = false;
    throw std::bad_alloc{};
  }

  if (void *memory = std::malloc(bytes == 0 ? 1 : bytes)) {
    return memory;
  }

  throw std::bad_alloc{};
}

void operator delete(void *memory) noexcept {
  std::free(memory);
}

void operator delete(void *memory, std::size_t) noexcept {
  std::free(memory);
}

namespace {
using namespace portals;
int failures{};
static_assert(!std::is_copy_constructible_v<PreparedShadowTexture>);
static_assert(!std::is_move_constructible_v<PreparedShadowTexture>);
static_assert(!std::is_copy_assignable_v<PreparedShadowTexture>);
static_assert(!std::is_move_assignable_v<PreparedShadowTexture>);

void check(bool condition, const char *message) {
  if (!condition) {
    std::cerr << message << '\n';
    ++failures;
  }
}

void customOwnershipAndMask() {
  std::string first = "░ ";
  std::string second = " ░";
  const std::array<std::string_view, 2> input{first, second};
  auto source = ShadowTexture::fromRows(input);
  check(source.has_value(), "custom tile accepted");
  first.assign("destroyed");
  second.clear();

  if (!source) {
    return;
  }

  auto moved = std::move(*source);
  check(source->empty() && source->unicodeRows().empty(), "moved-from source becomes NONE");
  check(source->prepare().error() == ShadowTextureError::EMPTY, "moved-from preparation is typed");
  *source = std::move(moved);
  auto &self = *source;
  self = std::move(self);
  check(!source->empty(), "self-move retains source");

  const std::array<std::string_view, 2> same{"░ ", " ░"};
  auto independent = ShadowTexture::fromRows(same);
  check(independent && *source == *independent, "source equality uses content, not allocation identity");
  auto tile = source->prepare();
  auto duplicate = independent->prepare();
  check(tile && duplicate && **tile == **duplicate, "prepared equality uses content");

  if (!tile) {
    return;
  }

  check((*tile)->size() == CellSize{2, 2}, "owned tile dimensions");
  check((*tile)->graphemeIndex(0, 0).has_value(), "first selected cell");
  check(!(*tile)->graphemeIndex(1, 0), "transparent space");
  check(!(*tile)->graphemeIndex(0, 1), "second row hole");
  check((*tile)->graphemeIndex(1, 1).has_value(), "second row glyph");
  check(!(*tile)->graphemeIndex(2, 0), "out of bounds is transparent");
  const auto index = *(*tile)->graphemeIndex(1, 1);
  const auto glyph = (*tile)->text().graphemes()[index];
  check((*tile)->text().bytes().substr(glyph.byte_begin, glyph.byte_end - glyph.byte_begin) == "░",
        "index points to owned original glyph");
}

void validationAndLimits() {
  const std::array<std::string_view, 2> uneven{"xx", "x"};
  check(ShadowTexture::fromRows(uneven).error() == ShadowTextureError::NON_RECTANGULAR, "ragged tile rejected");
  const std::array<std::string_view, 1> wide{"界"};
  check(ShadowTexture::fromRows(wide).error() == ShadowTextureError::INVALID_GLYPH, "two-cell glyph rejected");
  const std::array<std::string_view, 1> control{"\x1b"};
  check(ShadowTexture::fromRows(control).error() == ShadowTextureError::INVALID_GLYPH, "control rejected");
  const std::array<std::string_view, 1> invalid{"\xff"};
  check(ShadowTexture::fromRows(invalid).error() == ShadowTextureError::INVALID_TEXT, "invalid UTF-8 rejected");
  const std::array<std::string_view, 1> unicode{"x "};
  const std::array<std::string_view, 1> mismatch{" x"};
  check(ShadowTexture::fromRows(unicode, mismatch).error() == ShadowTextureError::MASK_MISMATCH,
        "ASCII fallback must retain holes");
  auto limits = TextLimits{};
  limits.max_input_bytes = 3;
  check(ShadowTexture::fromRows(unicode, {}, limits).error() == ShadowTextureError::LIMIT,
        "combined source bytes capped before fallback allocation");
  check(ShadowTexture{}.prepare().error() == ShadowTextureError::EMPTY, "empty source not drawable");
}

void allocationFailures() {
  const std::array<std::string_view, 1> row{"x"};
  fail_next_allocation = true;
  const auto source = ShadowTexture::fromRows(row);
  check(!source && source.error() == ShadowTextureError::ALLOCATION_FAILURE, "source allocation failure is typed");
  fail_next_allocation = true;
  const auto prepared = ShadowTexture::checkerboard().prepare();
  check(!prepared && prepared.error() == ShadowTextureError::ALLOCATION_FAILURE,
        "preparation allocation failure is typed");
}

// Every allocation point is failed persistently, including Debug iterator bookkeeping.
template <class Factory> void sweepAllocationBudget(Factory factory, const char *message) {
  allocation_count = 0;
  diagnostic_phase = "allocation baseline";
  diagnostic_scenario = message;
  count_allocations = true;
  auto baseline = factory();
  count_allocations = false;
  check(baseline.has_value(), "budget sweep baseline succeeds");
  const auto count = allocation_count;

  for (std::size_t budget = 0; budget < count; ++budget) {
    diagnostic_phase = "allocation sweep";
    diagnostic_budget = budget;
    allocation_budget = static_cast<std::ptrdiff_t>(budget);

    try {
      auto result = factory();
      allocation_budget = -1;
      check(!result && result.error() == ShadowTextureError::ALLOCATION_FAILURE, message);
    } catch (...) {
      allocation_budget = -1;
      check(false, "allocation budget failure escaped texture factory");
    }
  }
}

void allAllocationSites() {
  const std::array<std::string_view, 2> unicode{"░ ░ ░ ░ ░ ░ ░ ░ ░ ░ ░ ░ ░ ░ ░ ░ ", " ░ ░ ░ ░ ░ ░ ░ ░ ░ ░ ░ ░ ░ ░ ░ ░"};
  const std::array<std::string_view, 2> ascii{"# # # # # # # # # # # # # # # # ", " # # # # # # # # # # # # # # # #"};
  sweepAllocationBudget(
    [&] {
      return ShadowTexture::fromRows(unicode);
    },
    "auto-fallback source OOM is typed");
  sweepAllocationBudget(
    [&] {
      return ShadowTexture::fromRows(unicode, ascii);
    },
    "explicit-fallback source OOM is typed");
  auto custom = ShadowTexture::fromRows(unicode);

  if (!custom) {
    check(false, "custom sweep source created");

    return;
  }

  sweepAllocationBudget(
    [&] {
      return custom->prepare();
    },
    "custom Unicode preparation OOM is typed");
  sweepAllocationBudget(
    [&] {
      return custom->prepare({}, {GlyphProfile::ASCII});
    },
    "custom ASCII preparation OOM is typed");
  sweepAllocationBudget(
    [] {
      return ShadowTexture::checkerboard().prepare();
    },
    "builtin Unicode preparation OOM is typed");
  sweepAllocationBudget(
    [] {
      return ShadowTexture::checkerboard().prepare({}, {GlyphProfile::ASCII});
    },
    "builtin ASCII preparation OOM is typed");
  sweepAllocationBudget(
    [] {
      return ShadowTexture::checkerboard().prepare({AmbiguousWidth::WIDE});
    },
    "admission fallback preparation OOM is typed");
}

void builtinFallbackAndPolicy() {
  const std::array presets{ShadowTexture::light(),    ShadowTexture::medium(),       ShadowTexture::dense(),
                           ShadowTexture::dots(),     ShadowTexture::checkerboard(), ShadowTexture::slash(),
                           ShadowTexture::backslash()};

  for (const auto &source : presets) {
    const auto unicode = source.prepare();
    const auto ascii = source.prepare({}, {GlyphProfile::ASCII});
    check(unicode && ascii, "both builtin maps prepare");

    if (!unicode || !ascii) {
      continue;
    }

    check((*unicode)->size() == (*ascii)->size(), "builtin maps retain dimensions");

    if (source.builtin() == ShadowTexturePattern::DOTS) {
      const auto size = (*unicode)->size();

      for (std::size_t y = 0; y < static_cast<std::size_t>(size.height); ++y) {
        for (std::size_t x = 0; x < static_cast<std::size_t>(size.width); ++x) {
          check((*unicode)->graphemeIndex(x, y).has_value() && (*ascii)->graphemeIndex(x, y).has_value(),
                "dotted grain has no empty-cell gaps in either map");
        }
      }
    }

    for (const unsigned char byte : (*ascii)->text().bytes()) {
      check(byte <= 0x7f, "ASCII profile emits only ASCII");
    }
  }

  WidthPolicy policy{AmbiguousWidth::WIDE, EmojiWidth::TWO, 17};
  const auto fallback = ShadowTexture::checkerboard().prepare(policy);
  check(fallback && (*fallback)->policy() == policy, "fallback retains complete target policy");
  const auto bad = ShadowTexture::dots().prepare({}, {static_cast<GlyphProfile>(255)});
  check(!bad && bad.error() == ShadowTextureError::INVALID_SELECTION, "invalid profile rejected");
}
} // namespace

int main() {
  std::set_terminate(terminateDiagnostic);
  diagnostic_phase = "ownership and mask";
  customOwnershipAndMask();
  diagnostic_phase = "validation and limits";
  validationAndLimits();
  diagnostic_phase = "first allocation failure";
  allocationFailures();
  diagnostic_phase = "all allocation sites";
  allAllocationSites();
  diagnostic_phase = "builtin fallback and policy";
  diagnostic_scenario = "none";
  builtinFallbackAndPolicy();

  return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
