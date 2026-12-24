// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <limits>
#include <new>
#include <portals/drawing.hpp>

namespace {
struct Scratch {
  std::shared_ptr<portals::SourceBudget> root;
  std::size_t limit{}, live{};
  bool failed{};
  portals::drawing::Error error{portals::drawing::Error::RESOURCE_LIMIT};
};

struct alignas(std::max_align_t) Allocation {
  portals::SourceCredit credit;
  std::size_t bytes{};
  Scratch *scratch{};
};

#ifdef PORTALS_DRAWING_TEST_ALLOCATIONS
// Private same-translation-unit fault injection; never part of the library API.
thread_local std::size_t allocationOrdinal{};
thread_local std::size_t failAllocationOrdinal{};
thread_local std::size_t allocationSizes[512]{};
#endif
void *allocateGlyph(std::size_t bytes, void *user) noexcept {
  auto &s = *static_cast<Scratch *>(user);
#ifdef PORTALS_DRAWING_TEST_ALLOCATIONS
  ++allocationOrdinal;
  if (allocationOrdinal <= std::size(allocationSizes))
    allocationSizes[allocationOrdinal - 1] = bytes;
  if (allocationOrdinal == failAllocationOrdinal) {
    s.failed = true;
    s.error = portals::drawing::Error::ALLOCATION_FAILURE;
    return nullptr;
  }
#endif
  if (bytes > std::numeric_limits<std::size_t>::max() - sizeof(Allocation)) {
    s.failed = true;
    return nullptr;
  }
  const auto total = bytes + sizeof(Allocation);
  if (total > s.limit - s.live) {
    s.failed = true;
    return nullptr;
  }
  try {
    auto credit = s.root->reserve({.bytes = total});
    if (!credit) {
      s.error = credit.error() == portals::SourceError::WOULD_BLOCK ? portals::drawing::Error::WOULD_BLOCK
                                                                    : portals::drawing::Error::RESOURCE_LIMIT;
      s.failed = true;
      return nullptr;
    }
    auto *memory = std::malloc(total);
    if (!memory) {
      s.error = portals::drawing::Error::ALLOCATION_FAILURE;
      s.failed = true;
      return nullptr;
    }
    auto *a = ::new (memory) Allocation{std::move(*credit), total, &s};
    s.live += total;
    return a + 1;
  } catch (...) {
    s.error = portals::drawing::Error::ALLOCATION_FAILURE;
    s.failed = true;
    return nullptr;
  }
}

void freeGlyph(void *p, void *) noexcept {
  if (!p)
    return;
  auto *a = static_cast<Allocation *>(p) - 1;
  a->scratch->live -= a->bytes;
  auto credit = std::move(a->credit);
  a->~Allocation();
  std::free(a);
}
} // namespace

#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_assert(x) ((void)0)
#define STBTT_malloc(n, u) allocateGlyph(n, u)
#define STBTT_free(p, u) freeGlyph(p, u)
#include "builtin_font.inc"
#include "builtin_mono_font.inc"
#include "builtin_sans_font.inc"
#ifdef _MSC_VER
#  pragma warning(push)
#  pragma warning(disable : 4505 4244 4267)
#endif
#include "stb_truetype.h"
#ifdef _MSC_VER
#  pragma warning(pop)
#endif

namespace portals::drawing {
namespace detail {
struct FontState {
  SourceCredit credit;
  std::shared_ptr<SourceBudget> root;
  stbtt_fontinfo info{};
};
enum class Kind {
  LINE,
  RECTANGLE,
  TEXT
};

struct Command {
  Kind kind{};
  Point from{}, to{};
  double width{}, height{};
  Color color{};
  Font font;
  std::size_t offset{}, size{};
};

struct SceneState {
  SourceCredit credit;
  std::shared_ptr<SourceBudget> root;
  Limits limits;
  std::unique_ptr<Command[]> commands;
  std::unique_ptr<char[]> text;
  std::size_t count{}, used{};
};
} // namespace detail

namespace {
constexpr std::size_t OWNER_ALLOWANCE = 1024;
constexpr std::size_t MAX_FONT_TEXT_BYTES = 16384;
constexpr double MAX_FONT_HEIGHT = 256;

bool next(std::string_view s, std::size_t &i, int &cp) {
  if (i >= s.size())
    return false;
  const auto first = static_cast<unsigned char>(s[i++]);
  unsigned value{}, count{}, minimum{};
  if (first < 128) {
    value = first;
  } else if (first >= 0xc2 && first <= 0xdf) {
    value = first & 31;
    count = 1;
    minimum = 0x80;
  } else if (first >= 0xe0 && first <= 0xef) {
    value = first & 15;
    count = 2;
    minimum = 0x800;
  } else if (first >= 0xf0 && first <= 0xf4) {
    value = first & 7;
    count = 3;
    minimum = 0x10000;
  } else
    return false;
  if (s.size() - i < count)
    return false;
  for (unsigned n = 0; n < count; ++n) {
    const auto b = static_cast<unsigned char>(s[i++]);
    if ((b & 0xc0) != 0x80)
      return false;
    value = (value << 6) | (b & 63);
  }
  if (value < minimum || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff) || value < 32 || value == 127)
    return false;
  cp = static_cast<int>(value);
  return true;
}

bool positive(double n, double maximum) {
  return std::isfinite(n) && n > 0 && n <= maximum;
}

bool point(Point p, const Limits &l) {
  return std::isfinite(p.x) && std::isfinite(p.y) && std::abs(p.x) <= l.maxCoordinate &&
         std::abs(p.y) <= l.maxCoordinate;
}

Error admission(SourceError e) {
  return e == SourceError::NO_MEMORY ? Error::ALLOCATION_FAILURE
                                     : (e == SourceError::WOULD_BLOCK ? Error::WOULD_BLOCK : Error::RESOURCE_LIMIT);
}

Error rasterFailure(RasterError e) {
  if (e.kind == RasterErrorKind::RESOURCE_LIMIT || e.kind == RasterErrorKind::WORK_LIMIT)
    return Error::RESOURCE_LIMIT;
  if (e.kind == RasterErrorKind::ALLOCATION_FAILURE)
    return Error::ALLOCATION_FAILURE;
  if (e.kind == RasterErrorKind::CANCELLED)
    return Error::CANCELLED;
  return Error::RASTER_FAILURE;
}
} // namespace

Font::Font(std::shared_ptr<const detail::FontState> s) : state_(std::move(s)) {
}

bool Font::valid() const noexcept {
  return bool(state_);
}

std::expected<Font, Error> Font::builtinSerif(std::shared_ptr<SourceBudget> root) {
  return fromBuiltin(builtinFont, std::move(root));
}

std::expected<Font, Error> Font::builtinSans(std::shared_ptr<SourceBudget> root) {
  return fromBuiltin(builtinSansFont, std::move(root));
}

std::expected<Font, Error> Font::builtinMono(std::shared_ptr<SourceBudget> root) {
  return fromBuiltin(builtinMonoFont, std::move(root));
}

std::expected<Font, Error> Font::fromBuiltin(const unsigned char *bytes, std::shared_ptr<SourceBudget> root) {
  if (!root)
    return std::unexpected(Error::INVALID_ARGUMENT);

  auto credit = root->reserve({.bytes = sizeof(detail::FontState) + OWNER_ALLOWANCE});
  if (!credit)
    return std::unexpected(admission(credit.error()));

  try {
    auto state = std::make_shared<detail::FontState>();

    state->credit = std::move(*credit);
    state->root = std::move(root);

    if (!stbtt_InitFont(&state->info, bytes, 0))
      return std::unexpected(Error::INVALID_ARGUMENT);

    return Font(std::move(state));
  } catch (const std::bad_alloc &) {
    return std::unexpected(Error::ALLOCATION_FAILURE);
  }
}

std::expected<TextMetrics, Error> Font::measure(std::string_view text, double height) const {
  if (!state_ || text.size() > MAX_FONT_TEXT_BYTES || !positive(height, MAX_FONT_HEIGHT))
    return std::unexpected(Error::INVALID_ARGUMENT);
  const auto scale = stbtt_ScaleForPixelHeight(&state_->info, static_cast<float>(height));
  if (!(scale > 0) || !std::isfinite(scale))
    return std::unexpected(Error::INVALID_ARGUMENT);
  int ascent{}, descent{}, gap{};
  stbtt_GetFontVMetrics(&state_->info, &ascent, &descent, &gap);
  TextMetrics out{0, ascent * scale, -descent * scale, gap * scale};
  std::size_t offset{};
  int previous{};
  bool hasInk{};
  while (offset < text.size()) {
    int cp{};
    if (!next(text, offset, cp))
      return std::unexpected(Error::INVALID_ARGUMENT);
    if (!stbtt_FindGlyphIndex(&state_->info, cp))
      return std::unexpected(Error::UNSUPPORTED_GLYPH);
    int advance{}, bearing{};
    stbtt_GetCodepointHMetrics(&state_->info, cp, &advance, &bearing);
    out.advance += stbtt_GetCodepointKernAdvance(&state_->info, previous, cp) * scale;
    int x0{}, y0{}, x1{}, y1{};
    stbtt_GetCodepointBitmapBox(&state_->info, cp, scale, scale, &x0, &y0, &x1, &y1);
    if (x1 > x0 && y1 > y0) {
      const double left = std::floor(out.advance) + x0 - 1;
      const double right = std::floor(out.advance) + x1 + 1;
      const double top = y0 - 1;
      const double bottom = y1 + 1;
      out.inkLeft = hasInk ? std::min(out.inkLeft, left) : left;
      out.inkRight = hasInk ? std::max(out.inkRight, right) : right;
      out.inkTop = hasInk ? std::min(out.inkTop, top) : top;
      out.inkBottom = hasInk ? std::max(out.inkBottom, bottom) : bottom;
      hasInk = true;
    }
    out.advance += advance * scale;
    previous = cp;
  }
  return out;
}

Builder::Builder(std::shared_ptr<detail::SceneState> s) : state_(std::move(s)) {
}

std::expected<Builder, Error> Builder::create(std::shared_ptr<SourceBudget> root, Limits l) {
  if (!root || !l.maxCommands || !l.maxTextBytes || !l.maxScratchBytes || !l.maxWork ||
      !positive(l.maxCoordinate, 1000000000) || !positive(l.maxFontHeight, MAX_FONT_HEIGHT) ||
      !positive(l.maxStrokeWidth, 1024) || l.maxTextBytes > MAX_FONT_TEXT_BYTES)
    return std::unexpected(Error::INVALID_ARGUMENT);
  constexpr auto overhead = sizeof(detail::SceneState) + OWNER_ALLOWANCE;
  if (l.maxTextBytes > std::numeric_limits<std::size_t>::max() - overhead ||
      l.maxCommands > (std::numeric_limits<std::size_t>::max() - overhead - l.maxTextBytes) / sizeof(detail::Command))
    return std::unexpected(Error::RESOURCE_LIMIT);
  const auto bytes = overhead + l.maxTextBytes + l.maxCommands * sizeof(detail::Command);
  auto credit = root->reserve({.bytes = bytes});
  if (!credit)
    return std::unexpected(admission(credit.error()));
  try {
    auto s = std::make_shared<detail::SceneState>();
    s->credit = std::move(*credit);
    s->root = std::move(root);
    s->limits = l;
    s->commands = std::make_unique<detail::Command[]>(l.maxCommands);
    s->text = std::make_unique<char[]>(l.maxTextBytes);
    return Builder(std::move(s));
  } catch (const std::bad_alloc &) {
    return std::unexpected(Error::ALLOCATION_FAILURE);
  }
}

std::expected<void, Error> Builder::line(Point a, Point b, double width, Color color) {
  if (!state_ || !point(a, state_->limits) || !point(b, state_->limits) ||
      !positive(width, state_->limits.maxStrokeWidth))
    return std::unexpected(Error::INVALID_ARGUMENT);
  if (state_->count == state_->limits.maxCommands)
    return std::unexpected(Error::RESOURCE_LIMIT);
  auto &c = state_->commands[state_->count++];
  c.kind = detail::Kind::LINE;
  c.from = a;
  c.to = b;
  c.width = width;
  c.color = color;
  return {};
}

std::expected<void, Error> Builder::rectangle(Point a, double width, double height, Color color) {
  if (!state_ || !point(a, state_->limits) || !positive(width, state_->limits.maxCoordinate) ||
      !positive(height, state_->limits.maxCoordinate) || !point({a.x + width, a.y + height}, state_->limits))
    return std::unexpected(Error::INVALID_ARGUMENT);
  if (state_->count == state_->limits.maxCommands)
    return std::unexpected(Error::RESOURCE_LIMIT);
  auto &c = state_->commands[state_->count++];
  c.kind = detail::Kind::RECTANGLE;
  c.from = a;
  c.width = width;
  c.height = height;
  c.color = color;
  return {};
}

std::expected<void, Error> Builder::text(const Font &font, std::string_view text, Point origin, double height,
                                         Color color) {
  if (!state_ || !font.state_ || font.state_->root != state_->root || !point(origin, state_->limits) ||
      !positive(height, state_->limits.maxFontHeight))
    return std::unexpected(Error::INVALID_ARGUMENT);
  auto measured = font.measure(text, height);
  if (!measured)
    return std::unexpected(measured.error());
  if (state_->count == state_->limits.maxCommands || text.size() > state_->limits.maxTextBytes - state_->used)
    return std::unexpected(Error::RESOURCE_LIMIT);
  auto &c = state_->commands[state_->count];
  c.kind = detail::Kind::TEXT;
  c.font = font;
  c.from = origin;
  c.height = height;
  c.color = color;
  c.offset = state_->used;
  c.size = text.size();
  if (!text.empty())
    std::memcpy(state_->text.get() + state_->used, text.data(), text.size());
  state_->used += text.size();
  ++state_->count;
  return {};
}

std::expected<Scene, Error> Builder::finish() && {
  if (!state_)
    return std::unexpected(Error::INVALID_ARGUMENT);
  return Scene(std::move(state_));
}

Scene::Scene(std::shared_ptr<const detail::SceneState> s) : state_(std::move(s)) {
}

bool Scene::valid() const noexcept {
  return bool(state_);
}

std::expected<RasterImage, Error> Scene::render(const RasterContext &context, RasterExtent extent, Color background,
                                                std::stop_token stop) const {
  if (!state_ || extent.width <= 0 || extent.height <= 0)
    return std::unexpected(Error::INVALID_ARGUMENT);
  if (stop.stop_requested())
    return std::unexpected(Error::CANCELLED);
  const auto pixels = std::uint64_t(extent.width) * std::uint64_t(extent.height);
  if (pixels > state_->limits.maxWork)
    return std::unexpected(Error::RESOURCE_LIMIT);
  auto buffer = context.makeBuffer(extent);
  if (!buffer)
    return std::unexpected(rasterFailure(buffer.error()));
  auto data = buffer->pixels();
  std::size_t work{};
  auto scan = [&](int y) -> std::expected<void, Error> {
    if (stop.stop_requested())
      return std::unexpected(Error::CANCELLED);
    if (work >= state_->limits.maxWork)
      return std::unexpected(Error::RESOURCE_LIMIT);
    (void)y;
    return {};
  };
  auto blend = [&](int x, int y, Color c, unsigned coverage) {
    auto *p = data.data() + (std::size_t(y) * extent.width + x) * 3;
    p[0] = static_cast<unsigned char>((unsigned(p[0]) * (255 - coverage) + unsigned(c.red) * coverage + 127) / 255);
    p[1] = static_cast<unsigned char>((unsigned(p[1]) * (255 - coverage) + unsigned(c.green) * coverage + 127) / 255);
    p[2] = static_cast<unsigned char>((unsigned(p[2]) * (255 - coverage) + unsigned(c.blue) * coverage + 127) / 255);
  };
  for (int y = 0; y < extent.height; ++y) {
    if (auto ok = scan(y); !ok)
      return std::unexpected(ok.error());
    for (int x = 0; x < extent.width; ++x) {
      blend(x, y, background, 255);
      ++work;
    }
  }
  for (std::size_t n = 0; n < state_->count; ++n) {
    const auto &c = state_->commands[n];
    if (c.kind == detail::Kind::TEXT) {
      const auto &info = c.font.state_->info;
      const auto scale = stbtt_ScaleForPixelHeight(&info, static_cast<float>(c.height));
      double pen = c.from.x;
      std::size_t offset{};
      int previous{};
      while (offset < c.size) {
        if (stop.stop_requested())
          return std::unexpected(Error::CANCELLED);
        int cp{};
        if (!next({state_->text.get() + c.offset, c.size}, offset, cp))
          return std::unexpected(Error::INVALID_ARGUMENT);
        pen += stbtt_GetCodepointKernAdvance(&info, previous, cp) * scale;
        Scratch scratch{state_->root, state_->limits.maxScratchBytes};
        auto local = info;
        local.userdata = &scratch;
        // Admit bitmap preparation and composition before the native rasterizer allocates.
        int x0{}, y0{}, x1{}, y1{};
        stbtt_GetCodepointBitmapBox(&local, cp, scale, scale, &x0, &y0, &x1, &y1);
        if (x1 < x0 || y1 < y0)
          return std::unexpected(Error::INVALID_ARGUMENT);
        const auto glyphPixels = std::uint64_t(x1 - x0) * std::uint64_t(y1 - y0);
        if (glyphPixels > (state_->limits.maxWork - work) / 2)
          return std::unexpected(Error::RESOURCE_LIMIT);
        int w{}, h{}, dx{}, dy{};
        auto *mask = stbtt_GetCodepointBitmap(&local, scale, scale, cp, &w, &h, &dx, &dy);

        struct Mask {
          unsigned char *p;

          ~Mask() {
            freeGlyph(p, nullptr);
          }
        } owner{mask};

        if (scratch.failed)
          return std::unexpected(scratch.error);
        if (w != x1 - x0 || h != y1 - y0 || dx != x0 || dy != y0)
          return std::unexpected(Error::INVALID_ARGUMENT);
        work += static_cast<std::size_t>(glyphPixels);
        const double px = std::floor(pen) + dx, py = std::floor(c.from.y) + dy;
        for (int y = 0; y < h; ++y) {
          if (auto ok = scan(y); !ok)
            return std::unexpected(ok.error());
          for (int x = 0; x < w; ++x) {
            ++work;
            if (mask && px + x >= 0 && py + y >= 0 && px + x < extent.width && py + y < extent.height)
              blend(int(px + x), int(py + y), c.color, mask[y * w + x]);
          }
        }
        int advance{}, bearing{};
        stbtt_GetCodepointHMetrics(&info, cp, &advance, &bearing);
        pen += advance * scale;
        previous = cp;
      }
      continue;
    }
    const auto pad = c.kind == detail::Kind::LINE ? c.width / 2 + 1 : 0;
    const auto end = c.kind == detail::Kind::LINE ? c.to : Point{c.from.x + c.width, c.from.y + c.height};
    const int left = int(std::clamp(std::floor(std::min(c.from.x, end.x) - pad), 0.0, double(extent.width)));
    const int right = int(std::clamp(std::ceil(std::max(c.from.x, end.x) + pad), 0.0, double(extent.width)));
    const int top = int(std::clamp(std::floor(std::min(c.from.y, end.y) - pad), 0.0, double(extent.height)));
    const int bottom = int(std::clamp(std::ceil(std::max(c.from.y, end.y) + pad), 0.0, double(extent.height)));
    if (std::uint64_t(right - left) * std::uint64_t(bottom - top) > state_->limits.maxWork - work)
      return std::unexpected(Error::RESOURCE_LIMIT);
    const double vx = end.x - c.from.x, vy = end.y - c.from.y, length = vx * vx + vy * vy;
    for (int y = top; y < bottom; ++y) {
      if (auto ok = scan(y); !ok)
        return std::unexpected(ok.error());
      for (int x = left; x < right; ++x) {
        ++work;
        double coverage = 1;
        if (c.kind == detail::Kind::LINE) {
          const auto t =
            length ? std::clamp(((x + 0.5 - c.from.x) * vx + (y + 0.5 - c.from.y) * vy) / length, 0.0, 1.0) : 0;
          const auto distance = std::hypot(x + 0.5 - c.from.x - t * vx, y + 0.5 - c.from.y - t * vy);
          coverage = std::clamp(c.width / 2 + 0.5 - distance, 0.0, 1.0);
        }
        blend(x, y, c.color, static_cast<unsigned>(coverage * 255));
      }
    }
  }
  auto image = std::move(*buffer).seal();
  if (!image)
    return std::unexpected(rasterFailure(image.error()));
  return *image;
}
} // namespace portals::drawing
