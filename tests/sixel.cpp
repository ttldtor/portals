// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include "../src/render/work_lease.hpp"
#include "support/vt_oracle.hpp"
#include <portals/sixel.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <type_traits>
#include <vector>

namespace {
using namespace portals;
int failures{};
std::size_t checks{};
constexpr RasterWriterProfile PROFILE{37, 9, true, true, true, true};

void check(bool condition, const char *message) {
  ++checks;

  if (!condition) {
    ++failures;
    std::cerr << message << '\n';
  }
}

template <class T, class E> T require(std::expected<T, E> value) {
  if (!value) {
    throw std::runtime_error("unexpected fixture failure");
  }

  if constexpr (!std::is_void_v<T>) {
    return std::move(*value);
  }
}

// Independent protocol interpreter. The background starts untouched, so a zero
// bit is observably different from painting black or clearing an entire band.
class SixelOracle {
public:
  explicit SixelOracle(std::span<const std::uint8_t> encoded)
      : bytes_(reinterpret_cast<const char *>(encoded.data()), encoded.size()) {
    literal("\x1bP");
    const auto aspect = number();

    literal(";");
    const auto background = number();

    literal(";");
    const auto grid = number();

    literal("q\"");
    const auto vertical = number();

    literal(";");
    const auto horizontal = number();

    literal(";");
    width = number();
    literal(";");
    height = number();

    if (aspect != 0 || background != 1 || grid != 0 || vertical != 1 || horizontal != 1 || width <= 0 || width > 4096 ||
        height <= 0 || height > 4096) {
      throw std::runtime_error("unexpected SIXEL raster attributes");
    }

    pixels.assign(static_cast<std::size_t>(width) * height, -1);

    while (!bytes_.starts_with("\x1b\\")) {
      if (bytes_.empty()) {
        throw std::runtime_error("unterminated SIXEL");
      }

      const auto control = bytes_.front();

      bytes_.remove_prefix(1);

      if (control == '#') {
        color();
      } else if (control == '$') {
        x_ = 0;
      } else if (control == '-') {
        x_ = 0;
        y_ += 6;
      } else if (control == '!') {
        const auto count = number();

        if (bytes_.empty() || count <= 0) {
          throw std::runtime_error("invalid SIXEL repeat");
        }

        const auto sixel = bytes_.front();

        bytes_.remove_prefix(1);
        draw(sixel, count);
      } else {
        draw(control, 1);
      }
    }

    literal("\x1b\\");

    if (!bytes_.empty()) {
      throw std::runtime_error("bytes outside the image protocol envelope");
    }
  }

  int at(int x, int y) const {
    return pixels.at(static_cast<std::size_t>(y * width + x));
  }

  int width{};
  int height{};
  std::vector<int> pixels;
  std::array<std::array<int, 3>, 256> palette{};
  std::array<bool, 256> defined{};

private:
  void literal(std::string_view expected) {
    if (!bytes_.starts_with(expected)) {
      throw std::runtime_error("invalid SIXEL grammar");
    }

    bytes_.remove_prefix(expected.size());
  }

  int number() {
    if (bytes_.empty() || bytes_.front() < '0' || bytes_.front() > '9') {
      throw std::runtime_error("missing SIXEL number");
    }

    int value{};

    while (!bytes_.empty() && bytes_.front() >= '0' && bytes_.front() <= '9') {
      if (value > 1000000) {
        throw std::runtime_error("unbounded SIXEL number");
      }

      value = value * 10 + bytes_.front() - '0';
      bytes_.remove_prefix(1);
    }

    return value;
  }

  void color() {
    selected_ = number();

    if (selected_ < 0 || selected_ >= 256) {
      throw std::runtime_error("SIXEL palette index out of range");
    }

    if (bytes_.starts_with(';')) {
      literal(";2;");

      auto &entry = palette[static_cast<std::size_t>(selected_)];

      entry[0] = number();
      literal(";");
      entry[1] = number();
      literal(";");
      entry[2] = number();
      defined[static_cast<std::size_t>(selected_)] = true;
    }
  }

  void draw(char sixel, int count) {
    if (sixel < '?' || sixel > '~' || selected_ < 0 || !defined[static_cast<std::size_t>(selected_)] ||
        x_ + count > width) {
      throw std::runtime_error("invalid SIXEL drawing operation");
    }

    const auto mask = static_cast<unsigned>(sixel - '?');

    for (int bit = 0; bit < 6; ++bit) {
      if ((mask & (1u << bit)) == 0) {
        continue;
      }

      if (y_ + bit >= height) {
        throw std::runtime_error("paint beyond the declared image height");
      }

      for (int repeated = 0; repeated < count; ++repeated) {
        pixels[static_cast<std::size_t>((y_ + bit) * width + x_ + repeated)] = selected_;
      }
    }

    x_ += count;
  }

  std::string_view bytes_;
  int x_{};
  int y_{};
  int selected_{-1};
};

// The existing cell VT interpreter owns cursor/style semantics. This adapter
// only connects complete SIXEL envelopes to its cursor and qualified cell erase
// behavior. It does not simulate host DECSDM scrolling or qualify a physical WT.
class MixedCapture final : public FrameOutput {
public:
  MixedCapture() : cells(12, 3), pixels(24 * 15, -1) {
  }

  std::expected<void, TerminalError> submit(std::string bytes) override {
    if (!pending_.empty()) {
      return std::unexpected(TerminalError{TerminalErrorKind::OUTPUT_PENDING});
    }

    ++submissions;
    last_batch = bytes;
    pending_ = std::move(bytes);

    return {};
  }

  TerminalWrite flush(TerminalDeadline, std::stop_token stop) override {
    if (stop.stop_requested()) {
      return {TerminalStatus::STOPPED, 0, pending_.size(), {}};
    }

    const auto count = pending_.size();

    feed(pending_);
    pending_.clear();

    return {TerminalStatus::PROGRESS, count, 0, {}};
  }

  test_support::VtOracle cells;
  std::vector<int> pixels;
  std::size_t submissions{};
  std::size_t images{};
  std::size_t cell_writes{};
  std::string last_batch;

private:
  void feed(std::string_view bytes) {
    while (!bytes.empty()) {
      if (bytes.starts_with("\x1bP")) {
        const auto end = bytes.find("\x1b\\");

        if (end == std::string_view::npos) {
          throw std::runtime_error("incomplete image in complete writer transaction");
        }

        const auto encoded = bytes.substr(0, end + 2);
        const SixelOracle image({reinterpret_cast<const std::uint8_t *>(encoded.data()), encoded.size()});
        const auto cursor = cells.snapshot().cursor;

        if (cursor.x != 0 || cursor.y != 0 || image.width > 24 || image.height > 15) {
          throw std::runtime_error("writer placed image outside the fixture viewport");
        }

        for (int y = 0; y < image.height; ++y) {
          for (int x = 0; x < image.width; ++x) {
            if (image.at(x, y) >= 0) {
              pixels[static_cast<std::size_t>(y * 24 + x)] = image.at(x, y);
            }
          }
        }

        ++images;
        bytes.remove_prefix(encoded.size());

        continue;
      }

      if (bytes.starts_with("\x1b[")) {
        std::size_t length = 2;

        while (length < bytes.size() && (bytes[length] < '@' || bytes[length] > '~')) {
          ++length;
        }

        if (length == bytes.size()) {
          throw std::runtime_error("incomplete CSI in complete writer transaction");
        }

        const auto command = bytes.substr(0, length + 1);

        if (command == "\x1b[2J") {
          std::ranges::fill(pixels, -1);
        }

        cells.feed(command);
        bytes.remove_prefix(command.size());

        continue;
      }

      if (static_cast<unsigned char>(bytes.front()) >= ' ') {
        const auto length = bytes.find_first_of("\x1b\r\n\t");
        const auto printable = bytes.substr(0, length);
        const auto text = require(GraphemeText::from(printable));

        for (const auto &grapheme : text.graphemes()) {
          ++cell_writes;
          const auto cursor = cells.snapshot().cursor;

          for (int y = 0; y < 5; ++y) {
            for (int x = 0; x < grapheme.cells * 2; ++x) {
              pixels.at(static_cast<std::size_t>((cursor.y * 5 + y) * 24 + cursor.x * 2 + x)) = -1;
            }
          }

          cells.feed(printable.substr(grapheme.byte_begin, grapheme.byte_end - grapheme.byte_begin));
        }

        bytes.remove_prefix(printable.size());
        continue;
      }

      cells.feed(bytes.substr(0, 1));
      bytes.remove_prefix(1);
    }
  }

  std::string pending_;
};

struct Fixture {
  RasterContext resources = require(RasterContext::create());
  std::shared_ptr<RasterRenderer> renderer;

  explicit Fixture(std::size_t staging = 0) {
    SixelRendererOptions options;

    options.staging_chunk_bytes = staging;
    renderer = require(createSixelRenderer(PROFILE, options));
  }

  RasterImage image(RasterExtent size, bool uniform = false) {
    auto writable = require(resources.makeBuffer(size));
    auto pixels = writable.pixels();

    for (int y = 0; y < size.height; ++y) {
      for (int x = 0; x < size.width; ++x) {
        const auto offset = static_cast<std::size_t>(y * size.width + x) * 3;

        pixels[offset] = uniform ? std::uint8_t{255} : static_cast<std::uint8_t>(x * 53 + y * 17);
        pixels[offset + 1] = uniform ? std::uint8_t{0} : static_cast<std::uint8_t>(x * 19 + y * 47);
        pixels[offset + 2] = uniform ? std::uint8_t{0} : static_cast<std::uint8_t>(x * 71 + y * 29);
      }
    }

    return require(std::move(writable).seal());
  }

  RasterCommand command(RasterImage value, CanvasPixelRect destination, CanvasPixelRect clip,
                        CanvasPixelSize cell = {8, 16}) {
    const auto extent = value.extent();

    return {value,
            {0, 0, extent.width, extent.height},
            destination,
            clip,
            require(CellRect::from({}, {256, 256})),
            {cell, 4, RasterGeometryProvenance::EXPLICIT_OVERRIDE, resources.domainId()}};
  }

  RasterPayload encode(const RasterCommand &command, RasterPreparationLimits limits = {}) {
    RasterPreparation preparation(limits);

    return require(renderer->prepare(command, preparation, {}));
  }
};

void comparePixels(const RasterCommand &command, const SixelOracle &decoded) {
  const auto left = command.clip.x;
  const auto top = command.clip.y;

  check(decoded.width == left + command.clip.width && decoded.height == top + command.clip.height,
        "DCS extent includes precisely the transparent screen-origin prefix");

  for (int y = 0; y < decoded.height; ++y) {
    for (int x = 0; x < decoded.width; ++x) {
      if (x < left || y < top) {
        check(decoded.at(x, y) == -1, "left/top screen-origin prefix remains untouched");

        continue;
      }

      const auto destination_x = command.clip.x + x - left;
      const auto destination_y = command.clip.y + y - top;
      const auto source_x = command.source.x + static_cast<std::int64_t>(destination_x - command.destination.x) *
                                                 command.source.width / command.destination.width;
      const auto source_y = command.source.y + static_cast<std::int64_t>(destination_y - command.destination.y) *
                                                 command.source.height / command.destination.height;
      const auto offset =
        static_cast<std::size_t>(source_y) * command.image.stride() + static_cast<std::size_t>(source_x) * 3;
      const auto pixels = command.image.pixels();
      const auto expected = (pixels[offset] / 32) * 32 + (pixels[offset + 1] / 32) * 4 + pixels[offset + 2] / 64;

      check(decoded.at(x, y) == expected, "visible pixel preserves full source/destination nearest-neighbor mapping");
    }
  }
}

SixelRendererOptions anchoredOptions(std::size_t staging = 0) {
  SixelRendererOptions options;

  options.staging_chunk_bytes = staging;
  options.exact_colors[0] = {46, 52, 64};
  options.exact_colors[1] = {216, 222, 233};
  options.exact_color_count = 2;

  return options;
}

void exactPaletteAnchors(std::size_t staging = 0) {
  Fixture fixture(staging);
  auto options = anchoredOptions(staging);
  auto image = require(fixture.resources.makeBuffer({2, 2}));
  constexpr std::array<std::uint8_t, 12> PIXELS{46, 52, 64, 216, 222, 233, 255, 255, 170, 47, 53, 65};

  std::ranges::copy(PIXELS, image.pixels().begin());

  const auto first = fixture.command(require(std::move(image).seal()), {2, 3, 2, 2}, {2, 3, 2, 2});
  const auto second = fixture.command(fixture.image({3, 2}), {1, 1, 3, 2}, {2, 1, 2, 2});
  const auto baseline = fixture.encode(first);

  options.exact_colors.fill({46, 52, 64});
  options.exact_color_count = 0;
  fixture.renderer = require(createSixelRenderer(PROFILE, options));

  check(std::ranges::equal(baseline.bytes(), fixture.encode(first).bytes()),
        "zero active anchors preserve default RGB332 bytes and ignore unused entries");
  options = anchoredOptions(staging);
  fixture.renderer = require(createSixelRenderer(PROFILE, options));
  options.exact_colors.fill({});
  options.exact_color_count = 0;

  const auto encodedSecond = fixture.encode(second);
  const auto encodedFirst = fixture.encode(first);
  const auto repeatedSecond = fixture.encode(second);
  const auto repeatedFirst = fixture.encode(first);
  const SixelOracle decodedFirst(encodedFirst.bytes());
  const SixelOracle decodedSecond(encodedSecond.bytes());

  check(decodedFirst.palette[254] == std::array<int, 3>{18, 20, 25} && decodedFirst.at(2, 3) == 254,
        "#2e3440 selects its owned anchor register with nearest SIXEL RGB percentages");

  const auto &background = decodedFirst.palette[254];
  const std::array<int, 3> decodedRgb{(background[0] * 255 + 50) / 100, (background[1] * 255 + 50) / 100,
                                      (background[2] * 255 + 50) / 100};

  check(decodedRgb == std::array<int, 3>{46, 51, 64},
        "decoded dark background retains protocol precision rather than the blue RGB332 bin");
  check(decodedFirst.at(3, 3) == 255 && decodedFirst.palette[255] == std::array<int, 3>{85, 87, 91},
        "foreground remains in its own stable register after caller options are changed");
  check(decodedFirst.at(2, 4) < 254 && decodedFirst.at(2, 4) >= 0,
        "displaced RGB332 colors use an unreserved fallback instead of corrupting an anchor");
  check(decodedFirst.at(3, 4) == 254, "near-background antialias pixels may use the closer stable anchor");
  check(decodedFirst.at(0, 0) == -1 && decodedSecond.at(1, 1) == -1 && decodedSecond.at(2, 1) >= 0,
        "anchored palettes retain transparent prefixes and source clipping");
  check(decodedFirst.palette == decodedSecond.palette && decodedFirst.defined == decodedSecond.defined,
        "different images define identical registers and cannot recolor a retained neighbor");
  check(std::ranges::equal(encodedFirst.bytes(), repeatedFirst.bytes()) &&
          std::ranges::equal(encodedSecond.bytes(), repeatedSecond.bytes()),
        "image content and preparation order never mutate the renderer palette");
  check(fixture.renderer->profile() == PROFILE, "color anchors preserve the qualified writer profile");
}

void exactPaletteBoundsAndFailures() {
  Fixture fixture;
  auto options = anchoredOptions();

  for (const auto invalid : {std::size_t{17}, std::numeric_limits<std::size_t>::max()}) {
    options.exact_color_count = invalid;

    const auto result = createSixelRenderer(PROFILE, options);

    check(!result && result.error().kind == SceneWriterErrorKind::INVALID_ARGUMENT,
          "anchor count is validated before subtraction or array access");
  }

  options.exact_color_count = 2;
  options.exact_colors[1] = options.exact_colors[0];

  const auto duplicate = createSixelRenderer(PROFILE, options);

  check(!duplicate && duplicate.error().kind == SceneWriterErrorKind::INVALID_ARGUMENT,
        "duplicate active RGB anchors are rejected deterministically");
  options.exact_color_count = options.exact_colors.size();

  auto writable = require(fixture.resources.makeBuffer({16, 1}));

  for (std::size_t index = 0; index < options.exact_colors.size(); ++index) {
    const auto value = static_cast<std::uint8_t>(index * 17);

    options.exact_colors[index] = {value, value, value};
    std::fill_n(writable.pixels().data() + index * 3, 3, value);
  }

  fixture.renderer = require(createSixelRenderer(PROFILE, options));
  const auto command = fixture.command(require(std::move(writable).seal()), {0, 0, 16, 1}, {0, 0, 16, 1});
  const auto encoded = fixture.encode(command);
  const SixelOracle decoded(encoded.bytes());

  for (int index = 0; index < 16; ++index) {
    check(decoded.at(index, 0) == 240 + index, "all sixteen exact anchors receive distinct bounded registers");
  }

  for (int kind = 0; kind < 3; ++kind) {
    RasterPreparationLimits limits;

    if (kind == 0) {
      limits.max_work = 1;
    } else if (kind == 1) {
      limits.max_scratch_bytes = 1;
    } else {
      limits.max_encoded_bytes = 1;
    }

    auto domain = require(RasterPreparationDomain::create(limits));
    RasterPreparation preparation(domain);
    const auto failed = fixture.renderer->prepare(command, preparation, {});

    check(!failed && failed.error().kind ==
                       (kind == 0 ? SceneWriterErrorKind::WORK_LIMIT : SceneWriterErrorKind::RESOURCE_LIMIT),
          "anchored encoding retains independent work, scratch and encoded limits");
    check(domain.usage().allocations == 0 && domain.usage().scratch_bytes == 0 && domain.usage().encoded_bytes == 0,
          "failed anchored encoding returns every payload and scratch lease");
  }

  std::stop_source stop;

  stop.request_stop();

  RasterPreparation preparation;
  const auto cancelled = fixture.renderer->prepare(command, preparation, stop.get_token());

  check(!cancelled && cancelled.error().kind == SceneWriterErrorKind::CANCELLED,
        "anchored encoding observes cancellation without a partial payload");
}

void semanticFrames(std::size_t staging = 0) {
  Fixture fixture(staging);

  for (int height : {1, 2, 5, 6, 7, 11, 12, 13}) {
    auto command = fixture.command(fixture.image({9, height}), {0, 0, 9, height}, {0, 0, 9, height});
    const auto payload = fixture.encode(command);
    const SixelOracle decoded(payload.bytes());

    comparePixels(command, decoded);

    for (int color = 0; color < 256; ++color) {
      const std::array<int, 3> expected{((color / 32) % 8) * 100 / 7, ((color / 4) % 8) * 100 / 7,
                                        (color % 4) * 100 / 3};

      check(decoded.defined[static_cast<std::size_t>(color)] &&
              decoded.palette[static_cast<std::size_t>(color)] == expected,
            "every RGB332 register is defined independently in the payload");
    }
  }

  auto padded = fixture.command(fixture.image({4, 3}), {13, 25, 11, 13}, {13, 25, 11, 13}, {10, 20});
  const auto padded_payload = fixture.encode(padded);

  comparePixels(padded, SixelOracle(padded_payload.bytes()));

  auto cropped = fixture.command(fixture.image({9, 8}), {-5, -7, 23, 21}, {3, 2, 11, 9}, {10, 20});

  cropped.source = {1, 2, 6, 5};

  const auto cropped_payload = fixture.encode(cropped);

  comparePixels(cropped, SixelOracle(cropped_payload.bytes()));

  auto narrow = fixture.command(fixture.image({1, 7}), {9, 19, 1, 7}, {9, 19, 1, 7}, {10, 20});
  const auto narrow_payload = fixture.encode(narrow);

  comparePixels(narrow, SixelOracle(narrow_payload.bytes()));

  auto repeated = fixture.command(fixture.image({120, 7}, true), {0, 0, 120, 7}, {0, 0, 120, 7});
  const auto repeated_payload = fixture.encode(repeated);
  const auto bytes = repeated_payload.bytes();
  const std::string_view text(reinterpret_cast<const char *>(bytes.data()), bytes.size());

  comparePixels(repeated, SixelOracle(bytes));
  check(text.find("!120") != std::string_view::npos, "long same-mask runs use bounded SIXEL repeat syntax");

  auto black = require(fixture.resources.makeBuffer({3, 7}));
  auto black_command = fixture.command(require(std::move(black).seal()), {0, 0, 3, 7}, {0, 0, 3, 7});
  const auto black_payload = fixture.encode(black_command);
  const SixelOracle black_decoded(black_payload.bytes());

  check(std::ranges::all_of(black_decoded.pixels,
                            [](int pixel) {
                              return pixel == 0;
                            }),
        "RGB black is opaque color zero rather than transparent background");
}

void decimalAndRepeatBoundaries() {
  constexpr int MAX_TEST_WIDTH = 65535;
  constexpr int BAND_HEIGHT = 6;
  constexpr int RLE_MIN_REPEAT = 4;
  constexpr int MAX_ORACLE_WIDTH = 1000;
  constexpr std::size_t STAGING_BYTES = 4096;
  Fixture fixture;
  SixelRendererOptions options;

  options.max_encoded_extent = {MAX_TEST_WIDTH, BAND_HEIGHT};
  fixture.renderer = require(createSixelRenderer(PROFILE, options));
  options.staging_chunk_bytes = STAGING_BYTES;

  const auto staged_renderer = require(createSixelRenderer(PROFILE, options));
  const auto image = fixture.image({1, BAND_HEIGHT}, true);

  for (const int width : {3, 4, 9, 10, 99, 100, 999, 1000, 9999, 10000, MAX_TEST_WIDTH}) {
    auto command = fixture.command(image, {0, 0, width, BAND_HEIGHT}, {0, 0, width, BAND_HEIGHT}, {1, 1});

    command.cell_clip = require(CellRect::from({}, {width, BAND_HEIGHT}));

    const auto baseline = fixture.encode(command);
    RasterPreparation preparation;
    const auto staged = require(staged_renderer->prepare(command, preparation, {}));

    check(std::ranges::equal(baseline.bytes(), staged.bytes()),
          "decimal and repeat boundaries retain identical bytes in both storage modes");

    for (const auto bytes : {baseline.bytes(), staged.bytes()}) {
      const std::string_view text(reinterpret_cast<const char *>(bytes.data()), bytes.size());

      check(text.starts_with("\x1bP0;1;0q\"1;1;" + std::to_string(width) + ";" + std::to_string(BAND_HEIGHT)),
            "raster attributes retain their complete decimal width");
      check(text.ends_with("\x1b\\"), "decimal boundary payload retains its complete terminator");

      if (width >= RLE_MIN_REPEAT) {
        check(text.find("!" + std::to_string(width) + "~") != std::string_view::npos,
              "repeat length retains every decimal digit at a boundary");
      } else {
        check(text.find("~~~") != std::string_view::npos && text.find("!3~") == std::string_view::npos,
              "three repeated sixels remain literal below the RLE threshold");
      }

      // Keep the independent pixel oracle bounded; larger widths still exercise
      // exact decimal syntax, protocol termination and cross-mode byte identity.
      if (width <= MAX_ORACLE_WIDTH) {
        comparePixels(command, SixelOracle(bytes));
      }
    }
  }
}

void unscaledSourceSelection(std::size_t staging = 0) {
  Fixture fixture(staging);
  constexpr RasterExtent EXTENT{11, 13};
  constexpr std::size_t SOURCE_STRIDE = 40;
  const auto original = fixture.image(EXTENT);
  std::vector<std::uint8_t> padded(SOURCE_STRIDE * EXTENT.height, 255);

  for (int y = 0; y < EXTENT.height; ++y) {
    std::copy_n(original.pixels().data() + static_cast<std::size_t>(y) * original.stride(), EXTENT.width * 3,
                padded.data() + static_cast<std::size_t>(y) * SOURCE_STRIDE);
  }

  auto image = require(fixture.resources.copyRgb({EXTENT, SOURCE_STRIDE, padded}));

  std::ranges::fill(padded, 0);

  auto command = fixture.command(image, {-2, 1, 7, 8}, {0, 3, 5, 6});

  command.source = {2, 3, 7, 8};

  const auto payload = fixture.encode(command);

  comparePixels(command, SixelOracle(payload.bytes()));

  for (const auto width : {1, 2, 3, 4, 10}) {
    const auto run = fixture.command(fixture.image({width, 7}, true), {0, 0, width, 7}, {0, 0, width, 7});
    const auto encoded = fixture.encode(run);

    comparePixels(run, SixelOracle(encoded.bytes()));
  }
}

void invalidCommandsAndProfiles() {
  Fixture fixture;
  const auto valid = fixture.command(fixture.image({4, 4}), {0, 0, 4, 4}, {0, 0, 4, 4});
  auto reject = [&](RasterCommand command, SceneWriterErrorKind kind) {
    RasterPreparation preparation;
    const auto result = fixture.renderer->prepare(command, preparation, {});

    check(!result && result.error().kind == kind, "direct prepare rejects invalid geometry before sampling");
  };

  auto changed = valid;

  changed.image = {};
  reject(changed, SceneWriterErrorKind::INVALID_ARGUMENT);
  changed = valid;
  changed.source.x = -1;
  reject(changed, SceneWriterErrorKind::INVALID_ARGUMENT);
  changed = valid;
  changed.source.width = std::numeric_limits<std::int32_t>::max();
  reject(changed, SceneWriterErrorKind::INVALID_ARGUMENT);
  changed = valid;
  changed.destination = {std::numeric_limits<std::int32_t>::max(), 0, 4, 4};
  reject(changed, SceneWriterErrorKind::INVALID_ARGUMENT);
  changed = valid;
  changed.destination.width = 0;
  reject(changed, SceneWriterErrorKind::INVALID_ARGUMENT);
  changed = valid;
  changed.clip.width = 5;
  reject(changed, SceneWriterErrorKind::INVALID_ARGUMENT);
  changed = valid;
  changed.clip.x = -1;
  reject(changed, SceneWriterErrorKind::INVALID_ARGUMENT);
  changed = valid;
  changed.geometry.units_per_cell.height = 0;
  reject(changed, SceneWriterErrorKind::INVALID_ARGUMENT);
  changed = valid;
  ++changed.geometry.resource_domain;
  reject(changed, SceneWriterErrorKind::INVALID_ARGUMENT);
  changed = valid;
  changed.geometry.provenance = static_cast<RasterGeometryProvenance>(100);
  reject(changed, SceneWriterErrorKind::INVALID_ARGUMENT);
  changed = valid;
  changed.cell_clip = {};
  reject(changed, SceneWriterErrorKind::INVALID_ARGUMENT);

  auto small = require(createSixelRenderer(PROFILE, {{10, 20}}));
  auto padded = fixture.command(fixture.image({2, 2}), {9, 19, 2, 2}, {9, 19, 2, 2}, {10, 20});
  RasterPreparation preparation;
  const auto oversized = small->prepare(padded, preparation, {});

  check(!oversized && oversized.error().kind == SceneWriterErrorKind::RESOURCE_LIMIT,
        "extent cap includes padding rather than only visible dimensions");
  check(!createSixelRenderer(PROFILE, {{0, 1}}), "zero configured extent is rejected");
  check(createSixelRenderer(PROFILE, {{65535, 65535}}).has_value(), "maximum wire extents are configurable");
  check(!createSixelRenderer(PROFILE, {{65536, 6}}), "width beyond the terminal parameter limit is rejected");
  check(!createSixelRenderer(PROFILE, {{6, 65536}}), "height beyond the terminal parameter limit is rejected");

  const auto maximum = std::numeric_limits<std::int32_t>::max();
  auto very_wide = require(createSixelRenderer(PROFILE, {{65535, 6}}));
  auto expanded = valid;

  expanded.destination = expanded.clip = {0, 0, maximum, 6};
  expanded.geometry.units_per_cell = {1, 1};
  expanded.cell_clip = require(CellRect::from({}, {maximum, 6}));

  const auto unrepresentable_extent = very_wide->prepare(expanded, preparation, {});

  check(!unrepresentable_extent && unrepresentable_extent.error().kind == SceneWriterErrorKind::RESOURCE_LIMIT,
        "unrepresentable placement is rejected before sparse node allocation");

  for (int field = 0; field < 6; ++field) {
    auto profile = PROFILE;

    if (field == 0) {
      profile.identity = 0;
    } else if (field == 1) {
      profile.capability_revision = 0;
    } else if (field == 2) {
      profile.cell_write_erases_graphics = false;
    } else if (field == 3) {
      profile.transparent_subcell_padding = false;
    } else if (field == 4) {
      profile.screen_clear_erases_graphics = false;
    } else {
      profile.screen_origin = false;
    }

    const auto result = createSixelRenderer(profile);

    check(!result && result.error().kind == SceneWriterErrorKind::UNSUPPORTED_PROFILE,
          "factory requires all explicit host qualification fields");
  }

  check(fixture.renderer->profile() == PROFILE, "factory preserves exact caller-owned profile values");
}

void limitsAndLifetimes(std::size_t reservation = 1, std::size_t staging = 0) {
  Fixture fixture;
  SixelRendererOptions options;

  options.work_reservation_units = reservation;
  options.staging_chunk_bytes = staging;
  fixture.renderer = require(createSixelRenderer(PROFILE, options));
  const auto command = fixture.command(fixture.image({12, 9}), {3, 5, 12, 9}, {3, 5, 12, 9});

  for (int kind = 0; kind < 3; ++kind) {
    RasterPreparationLimits limits;

    if (kind == 0) {
      limits.max_encoded_bytes = 1;
    } else if (kind == 1) {
      limits.max_scratch_bytes = 1;
    } else {
      limits.max_work = 1;
    }

    auto domain = require(RasterPreparationDomain::create(limits));
    RasterPreparation preparation(domain);
    const auto before = domain.usage();
    const auto result = fixture.renderer->prepare(command, preparation, {});
    const auto after = domain.usage();

    check(!result && result.error().kind ==
                       (kind == 2 ? SceneWriterErrorKind::WORK_LIMIT : SceneWriterErrorKind::RESOURCE_LIMIT),
          "provider reports the exhausted byte/scratch/work budget");
    check(before.encoded_bytes == after.encoded_bytes && before.scratch_bytes == after.scratch_bytes &&
            before.allocations == after.allocations,
          "failed preparation releases every real scratch/encoded allocation");
  }

  std::stop_source stop;

  stop.request_stop();

  RasterPreparation preparation;
  const auto cancelled = fixture.renderer->prepare(command, preparation, stop.get_token());
  RasterPreparation batch_cancelled(RasterPreparationLimits{}, stop.get_token());
  const auto cancelled_batch = fixture.renderer->prepare(command, batch_cancelled, {});

  check(!cancelled && cancelled.error().kind == SceneWriterErrorKind::CANCELLED && !cancelled_batch &&
          cancelled_batch.error().kind == SceneWriterErrorKind::CANCELLED,
        "both provider and batch cancellation are observed without payload publication");

  const auto measured = fixture.encode(command).bytes().size();
  RasterPreparationLimits limits;

  limits.max_encoded_bytes = measured;

  auto domain = require(RasterPreparationDomain::create(limits));
  RasterPayload first;

  {
    RasterPreparation first_batch(domain);

    first = require(fixture.renderer->prepare(command, first_batch, {}));
  }

  const auto retained = domain.usage();

  {
    RasterPreparation second_batch(domain);
    const auto second = fixture.renderer->prepare(command, second_batch, {});

    check(!second && second.error().kind == SceneWriterErrorKind::RESOURCE_LIMIT,
          "payload lease consumes one shared quota even after its preparation service is gone");
  }

  check(domain.usage().encoded_bytes == retained.encoded_bytes && domain.usage().scratch_bytes == 0,
        "rejected concurrent payload does not leak scratch or release the retained payload");

  auto alias = first;

  first = {};
  fixture.resources.close();
  comparePixels(command, SixelOracle(alias.bytes()));

  check(domain.usage().encoded_bytes == measured && domain.usage().scratch_bytes == 0 &&
          domain.usage().allocations == 1,
        "immutable payload alias retains only one exact encoded allocation");

  alias = {};

  check(domain.usage().encoded_bytes == 0 && domain.usage().scratch_bytes == 0 && domain.usage().allocations == 0,
        "the last payload alias releases every retained allocation");
}

void concurrentPreparation(std::size_t staging = 0, bool anchors = false) {
  Fixture fixture(staging);

  if (anchors) {
    fixture.renderer = require(createSixelRenderer(PROFILE, anchoredOptions(staging)));
  }

  const auto command = fixture.command(fixture.image({17, 13}), {1, 2, 17, 13}, {1, 2, 17, 13});
  auto domain = require(RasterPreparationDomain::create());
  std::array<bool, 4> results{};
  std::array<std::thread, 4> workers;

  for (std::size_t index = 0; index < workers.size(); ++index) {
    workers[index] = std::thread([&, index] {
      RasterPreparation preparation(domain);
      const auto result = fixture.renderer->prepare(command, preparation, {});

      if (result) {
        const SixelOracle decoded(result->bytes());

        results[index] = decoded.at(0, 0) == -1 && decoded.at(1, 2) >= 0;
      }
    });
  }

  for (auto &worker : workers) {
    worker.join();
  }

  check(std::ranges::all_of(results,
                            [](bool value) {
                              return value;
                            }),
        "one immutable provider supports independent concurrent preparation calls");
  check(domain.usage().encoded_bytes == 0 && domain.usage().scratch_bytes == 0 && domain.usage().allocations == 0,
        "all concurrent preparation leases return their shared charges");
}

std::size_t remainingWork(RasterPreparation &preparation) {
  std::size_t remaining{};

  for (std::size_t bit = RasterPreparationLimits{}.max_work; bit != 0; bit >>= 1) {
    if (preparation.spend(bit)) {
      remaining += bit;
    }
  }

  return remaining;
}

void anchorComparisonWorkAdmission() {
  Fixture fixture;
  SixelRendererOptions options;

  options.exact_color_count = options.exact_colors.size();

  for (std::size_t index = 0; index < options.exact_colors.size(); ++index) {
    const auto value = static_cast<std::uint8_t>(index * 17);

    options.exact_colors[index] = {value, value, value};
  }

  const auto anchored = require(createSixelRenderer(PROFILE, options));
  auto buffer = require(fixture.resources.makeBuffer({1, 1}));

  std::ranges::fill(buffer.pixels(), 0);

  const auto command = fixture.command(require(std::move(buffer).seal()), {0, 0, 1, 1}, {0, 0, 1, 1});
  const auto cost = [&](const auto &renderer) {
    RasterPreparationLimits limits;
    RasterPreparation preparation(limits);
    const auto result = require(renderer->prepare(command, preparation, {}));
    const auto spent = limits.max_work - remainingWork(preparation);

    // Both providers use two passes; remove emitted-byte costs before comparing
    // pixel work so different decimal palette values cannot explain the result.
    return std::pair{spent, spent - 2 * result.bytes().size()};
  };
  const auto ordinaryCost = cost(fixture.renderer);
  const auto anchoredCost = cost(anchored);

  check(anchoredCost.second > ordinaryCost.second,
        "anchor comparison work is accounted independently of encoded palette byte lengths");
  RasterPreparationLimits limits;

  limits.max_work = ordinaryCost.first;

  auto domain = require(RasterPreparationDomain::create(limits));
  RasterPreparation preparation(domain);
  const auto failed = anchored->prepare(command, preparation, {});

  check(!failed && failed.error().kind == SceneWriterErrorKind::WORK_LIMIT && domain.usage().allocations == 0,
        "a budget for ordinary RGB332 cannot bypass the extra bounded anchor work");
}

void workReservationAccounting(std::size_t staging = 0, bool anchors = false) {
  Fixture fixture(staging);
  auto options = anchors ? anchoredOptions(staging) : SixelRendererOptions{};

  if (anchors) {
    fixture.renderer = require(createSixelRenderer(PROFILE, options));
  }

  options.work_reservation_units = 4096;
  options.staging_chunk_bytes = staging;

  auto batched = require(createSixelRenderer(PROFILE, options));

  for (const RasterExtent size : {RasterExtent{1, 1}, RasterExtent{7, 7}, RasterExtent{13, 5}}) {
    const auto command =
      fixture.command(fixture.image(size), {0, 0, size.width, size.height}, {0, 0, size.width, size.height});
    const auto measure = [&](const auto &renderer, bool reject_encoded = false) {
      RasterPreparationLimits limits;

      limits.max_work = 1024 * 1024;

      if (reject_encoded) {
        limits.max_encoded_bytes = 1;
      }

      RasterPreparation preparation(limits);
      const auto result = renderer->prepare(command, preparation, {});

      check(reject_encoded ? !result && result.error().kind == SceneWriterErrorKind::RESOURCE_LIMIT
                           : result.has_value(),
            "work reservation accounting fixture failed at an unexpected boundary");

      return limits.max_work - remainingWork(preparation);
    };
    const auto exact = measure(fixture.renderer);

    check(measure(batched) == exact, "unused work credits escaped provider return or changed exact work cost");
    check(measure(fixture.renderer, true) == measure(batched, true),
          "work credits escaped a failed encoded allocation");
    std::array<std::size_t, 2> failed_remainders{};
    std::size_t renderer_index{};

    for (const auto &renderer : {fixture.renderer, batched}) {
      RasterPreparationLimits limits;

      limits.max_work = exact;

      RasterPreparation enough(limits);

      check(renderer->prepare(command, enough, {}).has_value(),
            "work reservation rejected a budget that exactly fits the frame");

      limits.max_work = exact - 1;

      RasterPreparation short_budget(limits);
      const auto failed = renderer->prepare(command, short_budget, {});

      check(!failed && failed.error().kind == SceneWriterErrorKind::WORK_LIMIT,
            "work reservations bypassed the exact exhausted frame budget");
      failed_remainders[renderer_index++] = remainingWork(short_budget);
    }

    check(failed_remainders[0] == failed_remainders[1], "work credits escaped a failed work reservation");
  }

  for (const auto invalid : {std::size_t{0}, std::size_t{4097}}) {
    options.work_reservation_units = invalid;

    const auto result = createSixelRenderer(PROFILE, options);

    check(!result && result.error().kind == SceneWriterErrorKind::INVALID_ARGUMENT,
          "SIXEL accepted an invalid work reservation bound");
  }
}

void stagedByteIdentity() {
  constexpr std::size_t MAX_CHUNK_BYTES = 1024 * 1024;
  const SixelRendererOptions aggregate{{1920, 1080}, 4096};

  check(SixelRendererOptions{}.staging_chunk_bytes == 0 && aggregate.staging_chunk_bytes == 0,
        "default options and existing aggregate initializers retain two-pass encoding");

  Fixture fixture;

  for (const RasterExtent extent : {RasterExtent{3, 2}, RasterExtent{64, 49}}) {
    const auto command =
      fixture.command(fixture.image(extent), {0, 0, extent.width, extent.height}, {0, 0, extent.width, extent.height});
    const auto baseline = fixture.encode(command);

    check(baseline.bytes().size() <= 64 * 1024, "byte identity fixture fits within 64 minimum-size staging blocks");

    if (extent.width > 3) {
      check(baseline.bytes().size() > 4097, "high-entropy fixture crosses both small staging chunk boundaries");
    }

    for (const auto chunk : {std::size_t{1024}, std::size_t{4097}, std::size_t{65536}, MAX_CHUNK_BYTES}) {
      SixelRendererOptions options;

      options.staging_chunk_bytes = chunk;

      const auto renderer = require(createSixelRenderer(PROFILE, options));
      RasterPreparation preparation;
      const auto staged = require(renderer->prepare(command, preparation, {}));

      check(std::ranges::equal(baseline.bytes(), staged.bytes()),
            "single-pass chunk seams preserve every byte of the default two-pass payload");
      comparePixels(command, SixelOracle(staged.bytes()));
    }
  }

  SixelRendererOptions options;

  options.staging_chunk_bytes = MAX_CHUNK_BYTES + 1;

  const auto rejected = createSixelRenderer(PROFILE, options);

  check(!rejected && rejected.error().kind == SceneWriterErrorKind::INVALID_ARGUMENT,
        "staging blocks larger than one MiB are rejected at renderer creation");
}

void stagedQuotaRollback() {
  constexpr std::size_t CHUNK_BYTES = 4096;
  Fixture fixture(CHUNK_BYTES);
  const auto command = fixture.command(fixture.image({64, 49}), {0, 0, 64, 49}, {0, 0, 64, 49});
  RasterPreparation measured_preparation;
  const auto measured = require(fixture.renderer->prepare(command, measured_preparation, {}));
  const auto encoded_bytes = measured.bytes().size();
  const auto chunks = (encoded_bytes + CHUNK_BYTES - 1) / CHUNK_BYTES;
  const auto work = RasterPreparationLimits{}.max_work - remainingWork(measured_preparation);
  auto metadata_domain = require(RasterPreparationDomain::create());
  RasterPreparation metadata_preparation(metadata_domain);
  const auto batch_metadata = metadata_domain.usage().metadata_bytes;
  const auto metadata_probe = require(metadata_preparation.allocateScratch(1));
  const auto allocation_metadata = metadata_domain.usage().metadata_bytes - batch_metadata;

  check(chunks > 1, "quota rollback fixture emits a complete staging prefix before failure");

  for (int kind = 0; kind < 6; ++kind) {
    RasterPreparationLimits limits;

    if (kind == 0) {
      limits.max_allocations = 2;
    } else if (kind == 1) {
      // Nodes and every staging block still exist when final encoded storage is admitted.
      limits.max_allocations = chunks + 1;
    } else if (kind == 2) {
      // This admits the node allocation and one chunk, but not a second chunk.
      limits.max_scratch_bytes = 2 * CHUNK_BYTES - 1;
    } else if (kind == 3) {
      limits.max_encoded_bytes = encoded_bytes - 1;
    } else if (kind == 4) {
      limits.max_work = work - 1;
    } else {
      // Admit records for nodes and the first staging block, but not the next block.
      limits.max_metadata_bytes = batch_metadata + 2 * allocation_metadata;
    }

    auto domain = require(RasterPreparationDomain::create(limits));
    RasterPreparation preparation(domain);
    const auto before = domain.usage();
    const auto failed = fixture.renderer->prepare(command, preparation, {});
    const auto after = domain.usage();

    check(!failed &&
            failed.error().kind ==
              (kind == 4 ? SceneWriterErrorKind::WORK_LIMIT : SceneWriterErrorKind::RESOURCE_LIMIT) &&
            failed.error().id == command.image.id(),
          "staged prefix failure reports the exhausted quota and image identity");
    check(after.encoded_bytes == before.encoded_bytes && after.scratch_bytes == before.scratch_bytes &&
            after.allocations == before.allocations && after.metadata_bytes == before.metadata_bytes,
          "staged prefix rollback releases scratch, final storage, records and metadata");
    check(remainingWork(preparation) < limits.max_work, "staged rollback retains consumed work charges");
  }

  SixelRendererOptions options;

  options.staging_chunk_bytes = (encoded_bytes + 63) / 64;

  auto at_limit = require(createSixelRenderer(PROFILE, options));
  RasterPreparation at_limit_preparation;
  const auto full_table = require(at_limit->prepare(command, at_limit_preparation, {}));

  check((encoded_bytes + options.staging_chunk_bytes - 1) / options.staging_chunk_bytes == 64 &&
          std::ranges::equal(measured.bytes(), full_table.bytes()),
        "all sixty-four staging blocks can contribute bytes to the final payload");

  options.staging_chunk_bytes = (encoded_bytes - 1) / 64;

  auto bounded = require(createSixelRenderer(PROFILE, options));
  auto domain = require(RasterPreparationDomain::create());
  RasterPreparation preparation(domain);
  const auto before = domain.usage();
  const auto exhausted = bounded->prepare(command, preparation, {});
  const auto after = domain.usage();

  check(!exhausted && exhausted.error().kind == SceneWriterErrorKind::RESOURCE_LIMIT,
        "staging never allocates a sixty-fifth block or falls back to the two-pass encoder");
  check(after.encoded_bytes == before.encoded_bytes && after.scratch_bytes == before.scratch_bytes &&
          after.allocations == before.allocations && after.metadata_bytes == before.metadata_bytes,
        "staging block exhaustion releases all sixty-four prefix blocks");
}

void workLeaseBoundaries() {
  static_assert(!std::is_copy_constructible_v<detail::RasterWorkLease>);
  static_assert(!std::is_move_constructible_v<detail::RasterWorkLease>);
  RasterPreparationLimits limits;

  limits.max_work = 5000;

  RasterPreparation preparation(limits);

  {
    detail::RasterWorkLease lease(preparation, 4096);

    check(lease.spend(1).has_value(), "work lease acquires credits");
    check(!preparation.spend(1000), "live work credits were not included in shared admission");
    lease.release();
    lease.release();
  }

  check(preparation.spend(4999).has_value() && !preparation.spend(1),
        "work lease release lost consumed work, leaked credits or refunded twice");

  RasterPreparation destructor_budget(limits);

  {
    detail::RasterWorkLease lease(destructor_budget, 4096);

    check(lease.spend(1).has_value(), "destructor work lease reservation");
  }

  check(destructor_budget.spend(4999).has_value() && !destructor_budget.spend(1),
        "work lease destructor failed to return precisely the unused credits");

  limits.max_work = 3;

  RasterPreparation near_limit(limits);
  detail::RasterWorkLease near_lease(near_limit, 4096);

  check(near_lease.spend(2).has_value() && !near_lease.spend(2) && near_limit.spend(1).has_value(),
        "near-limit work fallback rejected valid work or consumed a failed reservation");

  limits.max_work = 5000;

  for (const bool zero_probe : {false, true}) {
    std::stop_source stop;
    RasterPreparation cancelled(limits, stop.get_token());
    detail::RasterWorkLease lease(cancelled, 4096);

    check(lease.spend(1).has_value(), "cancelled lease has outstanding credits");
    stop.request_stop();

    if (zero_probe) {
      const auto stopped = lease.spend(0);

      check(!stopped && stopped.error().kind == SceneWriterErrorKind::CANCELLED,
            "zero-work probe ignored batch cancellation with outstanding credits");
    } else {
      std::size_t accepted{};
      auto result = lease.spend(1);

      while (result && accepted < 4096) {
        ++accepted;
        result = lease.spend(1);
      }

      check(!result && result.error().kind == SceneWriterErrorKind::CANCELLED && accepted < 4096,
            "work credits delayed batch cancellation beyond 4096 logical units");
    }
  }
}

void colorKeyTransparency(std::size_t staging) {
  Fixture fixture(staging);
  auto writable = require(fixture.resources.makeBuffer({3, 7}));
  for (int y = 0; y < 7; ++y) {
    const std::array<std::uint8_t, 9> row{40, 44, 52, 41, 44, 52, 255, 0, 0};
    std::copy(row.begin(), row.end(), writable.pixels().begin() + y * 9);
  }
  const auto image = require(std::move(writable).seal());
  auto command = fixture.command(image, {0, 0, 6, 14}, {1, 1, 5, 13});
  const auto opaque = fixture.encode(command);
  command.transparent_color = RgbColor{40, 44, 52};
  const SixelOracle decoded(fixture.encode(command).bytes());
  for (int y = 0; y < decoded.height; ++y) {
    for (int x = 0; x < decoded.width; ++x) {
      const bool painted = y >= 1 && x >= 2;
      check((decoded.pixels[static_cast<std::size_t>(y * decoded.width + x)] >= 0) == painted,
            "color key preserves near-key foreground, scaling, clipping and partial bands");
    }
  }
  command.transparent_color.reset();
  check(std::ranges::equal(opaque.bytes(), fixture.encode(command).bytes()), "unkeyed encoding remains byte-identical");
  auto allKey = fixture.command(fixture.image({3, 7}, true), {0, 0, 3, 7}, {0, 0, 3, 7});
  allKey.transparent_color = RgbColor{255, 0, 0};
  const SixelOracle empty(fixture.encode(allKey).bytes());
  check(std::ranges::all_of(empty.pixels,
                            [](int pixel) {
                              return pixel == -1;
                            }),
        "all-key image is a valid transparent payload");
  auto profile = PROFILE;
  profile.opaque_raster_updates = true;
  fixture.renderer = require(createSixelRenderer(profile));
  RasterPreparation preparation;
  const auto rejected = fixture.renderer->prepare(allKey, preparation, {});
  check(!rejected && rejected.error().kind == SceneWriterErrorKind::UNSUPPORTED_PROFILE,
        "keyed image rejects unsafe opaque-update profile");
}

void realMixedTransactions(bool opaqueUpdates, std::size_t reservation = 1, std::size_t staging = 0) {
  Fixture fixture;
  auto profile = PROFILE;

  profile.opaque_raster_updates = opaqueUpdates;
  SixelRendererOptions rendererOptions;

  rendererOptions.work_reservation_units = reservation;
  rendererOptions.staging_chunk_bytes = staging;
  fixture.renderer = require(createSixelRenderer(profile, rendererOptions));

  const RasterPaintGeometry geometry{
    {2, 5}, 4, RasterGeometryProvenance::EXPLICIT_OVERRIDE, fixture.resources.domainId()};
  const SceneStamp stamp{1, 1, 1, PROFILE.capability_revision, PROFILE.identity};
  auto domain = require(RasterPreparationDomain::create());
  const auto viewport = require(CellRect::from({}, {12, 3}));
  auto red = fixture.image({6, 6}, true);
  auto blue_buffer = require(fixture.resources.makeBuffer({6, 6}));

  for (std::size_t index = 2; index < blue_buffer.pixels().size(); index += 3) {
    blue_buffer.pixels()[index] = 255;
  }

  auto blue = require(std::move(blue_buffer).seal());
  auto black_buffer = require(fixture.resources.makeBuffer({4, 7}));
  auto black = require(std::move(black_buffer).seal());
  MixedCapture output;
  SceneFrameWriterOptions options;

  options.geometry = geometry;
  options.preparation = domain;
  options.profile = profile;
  options.output_capacity_bytes = options.limits.max_output_bytes;

  SceneFrameWriter writer(output, options);

  auto prepared = [&](RasterImage first, std::string_view overlay = "T", std::optional<RgbColor> key = {}) {
    auto scene = require(SceneFrame::from({12, 3}, {}, geometry, stamp));

    require(
      scene.submit(RasterCommand{first, {0, 0, 6, 6}, {0, 0, 6, 6}, {0, 0, 6, 6}, viewport, geometry, 0, 0, key}));
    // Its screen-origin DCS height is fifteen: a partial final band ends exactly at
    // the viewport bottom. Real host scrolling is a separate physical smoke.
    require(scene.submit(RasterCommand{black, {0, 0, 4, 7}, {14, 8, 4, 7}, {14, 8, 4, 7}, viewport, geometry}));

    const auto label = require(GraphemeText::from(overlay));
    const RenderCommand text = TextCommand{{1, 0}, label, viewport, {}, 2};

    require(scene.submit(std::span(&text, 1)));

    auto composed = require(prepareSceneFrame(scene));

    return require(prepareSceneOutput(std::move(composed), fixture.renderer, domain));
  };

  auto compare = [&](int first_color) {
    check(output.cells.snapshot().cells[1].glyph == "T", "native text survives the real SIXEL writer transaction");

    for (int y = 0; y < 15; ++y) {
      for (int x = 0; x < 24; ++x) {
        int expected = -1;

        if (x < 6 && y < 6 && !(x >= 2 && x < 4 && y < 5)) {
          expected = first_color;
        }

        if (x >= 14 && x < 18 && y >= 8) {
          expected = 0;
        }

        check(output.pixels[static_cast<std::size_t>(y * 24 + x)] == expected,
              "real composed graphics preserve text occlusion, CUP placement and the neighboring image");
      }
    }
  };

  require(writer.submit(prepared(red), stamp));

  check(writer.flush(TerminalDeadline::max()).status == TerminalStatus::PROGRESS && output.images >= 2,
        "one writer emits two independently placed real SIXEL image regions");
  compare(224);
  const auto cellWrites = output.cell_writes;

  require(writer.submit(prepared(blue), stamp));

  check(writer.flush(TerminalDeadline::max()).status == TerminalStatus::PROGRESS,
        "image-only change produces a completed real mixed repaint");
  compare(3);
  check(opaqueUpdates ? output.cell_writes == cellWrites : output.cell_writes > cellWrites,
        "qualified opaque updates omit cell erasure while the conservative profile retains it");

  const auto submissions = output.submissions;

  require(writer.submit(prepared(blue), stamp));
  static_cast<void>(writer.flush(TerminalDeadline::max()));

  check(output.submissions == submissions, "unchanged mixed scene needs no additional terminal transaction");

  // Changing occlusion changes the final fragments, even when the image is identical.
  require(writer.submit(prepared(blue, "界"), stamp));
  static_cast<void>(writer.flush(TerminalDeadline::max()));
  check(output.pixels[4] == -1 && output.cells.snapshot().cells[1].glyph == "界",
        "wide overlay clears both covered cell boxes");
  require(writer.submit(prepared(blue, ""), stamp));
  static_cast<void>(writer.flush(TerminalDeadline::max()));
  check(output.pixels[2] == 3 && output.pixels[4] == 3,
        "removing the overlay restores the newly exposed image fragments");
  require(writer.submit(prepared(blue), stamp));
  static_cast<void>(writer.flush(TerminalDeadline::max()));
  compare(3);

  if (!opaqueUpdates) {
    const auto beforeKey = output.cell_writes;
    require(writer.submit(prepared(blue, "T", RgbColor{0, 0, 255}), stamp));
    static_cast<void>(writer.flush(TerminalDeadline::max()));
    check(output.pixels[0] == -1 && output.cell_writes > beforeKey,
          "key-only change erases the previous opaque pixels");
    require(writer.submit(prepared(blue, "T", RgbColor{255, 0, 0}), stamp));
    static_cast<void>(writer.flush(TerminalDeadline::max()));
    check(output.pixels[0] == 3, "changing the key restores newly visible pixels on the same image");
    require(writer.submit(prepared(blue), stamp));
    static_cast<void>(writer.flush(TerminalDeadline::max()));
    compare(3);
    auto overlap = require(SceneFrame::from({12, 3}, {}, geometry, stamp));
    require(overlap.submit(RasterCommand{blue, {0, 0, 6, 6}, {0, 0, 6, 6}, {0, 0, 6, 6}, viewport, geometry}));
    require(overlap.submit(
      RasterCommand{red, {0, 0, 6, 6}, {0, 0, 6, 6}, {0, 0, 6, 6}, viewport, geometry, 1, 0, RgbColor{255, 0, 0}}));
    auto composed = require(prepareSceneFrame(overlap));
    check(composed.rasters().size() == 1 && composed.rasters().front().image.id() == red.id(),
          "keyed upper clip retains full-clip knockout occlusion of lower raster");
    require(writer.submit(require(prepareSceneOutput(std::move(composed), fixture.renderer, domain)), stamp));
    static_cast<void>(writer.flush(TerminalDeadline::max()));
    check(output.pixels[0] == -1, "keyed upper raster exposes terminal cells rather than lower graphics");
  }

  auto cells = require(CellBuffer::from({12, 3}, {}));
  const auto label = require(GraphemeText::from("L"));

  require(cells.put({0, 0}, label, 0));
  require(writer.submit(std::move(cells)));

  check(writer.flush(TerminalDeadline::max()).status == TerminalStatus::PROGRESS &&
          output.last_batch.find("\x1bP") == std::string::npos && output.cells.snapshot().cells.front().glyph == "L" &&
          std::ranges::all_of(output.pixels,
                              [](int pixel) {
                                return pixel == -1;
                              }),
        "mixed-to-cell-only transition erases every retained image without another SIXEL payload");
}
} // namespace

int main() {
  try {
    colorKeyTransparency(0);
    colorKeyTransparency(4096);
    exactPaletteAnchors();
    exactPaletteAnchors(4096);
    exactPaletteBoundsAndFailures();
    anchorComparisonWorkAdmission();
    concurrentPreparation(0, true);
    concurrentPreparation(4096, true);
    workReservationAccounting(0, true);
    workReservationAccounting(4096, true);
    semanticFrames();
    semanticFrames(4096);
    unscaledSourceSelection();
    unscaledSourceSelection(4096);
    invalidCommandsAndProfiles();
    limitsAndLifetimes();
    limitsAndLifetimes(4096);
    limitsAndLifetimes(1, 4096);
    limitsAndLifetimes(4096, 4096);
    concurrentPreparation();
    concurrentPreparation(4096);
    workReservationAccounting();
    workReservationAccounting(4096);
    decimalAndRepeatBoundaries();
    stagedByteIdentity();
    stagedQuotaRollback();
    workLeaseBoundaries();
    realMixedTransactions(false);
    realMixedTransactions(true);
    realMixedTransactions(false, 4096);
    realMixedTransactions(true, 4096);
    realMixedTransactions(false, 1, 4096);
    realMixedTransactions(true, 4096, 4096);
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';

    return EXIT_FAILURE;
  }

  std::cout << "SIXEL semantic checks: " << checks << "; failures: " << failures << '\n';

  return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
