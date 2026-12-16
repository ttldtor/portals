// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "../src/text/code_decoded_input.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <doctest.h>
#include <expected>
#include <initializer_list>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
using portals::DocumentDecodePolicy;
using portals::DocumentDecoderOptions;
using portals::DocumentDecodeStatus;
using portals::DocumentEncoding;
using portals::SourceBudget;
using portals::SourceBudgetOptions;
using portals::SourceError;
using portals::detail::CodeByteInput;
using portals::detail::CodeDecodedInput;
using portals::detail::CodeInputFailure;
using portals::detail::CodeInputPosition;
using portals::detail::CodeScratchBudget;

template <class T, class E> T take(std::expected<T, E> value) {
  REQUIRE(value);

  return std::move(*value);
}

std::shared_ptr<SourceBudget> makeBudget() {
  return take(SourceBudget::create(SourceBudgetOptions{.maxBytes = 256 * 1024}));
}

std::shared_ptr<CodeScratchBudget> makeDisk(std::uint64_t bytes = 1024 * 1024) {
  return take(CodeScratchBudget::create(bytes));
}

std::string bytes(std::initializer_list<unsigned> values) {
  std::string result;

  for (const auto value : values) {
    result.push_back(static_cast<char>(value));
  }

  return result;
}

class RawInput final : public CodeByteInput {
public:
  explicit RawInput(std::string_view text) : text_(text) {
  }

  std::uint64_t size() const noexcept override {
    return text_.size();
  }

  std::expected<void, SourceError> read(std::uint64_t offset, std::span<std::byte> destination,
                                        std::stop_token stop) override {
    ++reads;
    largestRead = std::max(largestRead, destination.size());

    if (failure) {
      return std::unexpected(*failure);
    }

    if (stop.stop_requested()) {
      return std::unexpected(SourceError::CANCELLED);
    }

    if (offset > text_.size() || destination.size() > text_.size() - offset) {
      return std::unexpected(SourceError::INVALID_ARGUMENT);
    }

    if (tracking) {
      CHECK(offset == trackedEnd);
      trackedEnd += destination.size();
    }

    std::memcpy(destination.data(), text_.data() + static_cast<std::size_t>(offset), destination.size());

    if (cancelAfterRead) {
      cancelAfterRead->request_stop();
    }

    return {};
  }

  std::size_t reads{};
  std::size_t largestRead{};
  bool tracking{true};
  std::uint64_t trackedEnd{};
  std::optional<SourceError> failure;
  std::stop_source *cancelAfterRead{};

private:
  std::string_view text_;
};

std::string readAll(CodeDecodedInput &input) {
  std::string result(static_cast<std::size_t>(input.size()), '\0');

  REQUIRE(input.read(0, std::as_writable_bytes(std::span(result)), {}));

  return result;
}

void expectPosition(CodeInputPosition actual, std::uint64_t canonical, std::uint64_t source,
                    std::uint8_t canonicalLength, std::uint8_t sourceLength) {
  CHECK(actual.canonicalOffset == canonical);
  CHECK(actual.sourceOffset == source);
  CHECK(actual.canonicalLength == canonicalLength);
  CHECK(actual.sourceLength == sourceLength);
}
} // namespace

TEST_CASE("UTF encodings share canonical text while retaining original scalar byte intervals") {
  struct Case {
    DocumentEncoding encoding;
    std::string raw;
    std::uint8_t bom;
    std::uint64_t smile;
    std::uint8_t smileLength;
  };

  const std::array cases{
    Case{DocumentEncoding::UTF8, bytes({0xef, 0xbb, 0xbf, 0x41, 0xd0, 0x96, 0xf0, 0x9f, 0x99, 0x82, 13, 10}), 3, 6, 4},
    Case{DocumentEncoding::UTF16LE, bytes({0xff, 0xfe, 0x41, 0, 0x16, 4, 0x3d, 0xd8, 0x42, 0xde, 13, 0, 10, 0}), 2, 6,
         4},
    Case{DocumentEncoding::UTF16BE, bytes({0xfe, 0xff, 0, 0x41, 4, 0x16, 0xd8, 0x3d, 0xde, 0x42, 0, 13, 0, 10}), 2, 6,
         4},
    Case{DocumentEncoding::UTF32LE,
         bytes({0xff, 0xfe, 0, 0, 0x41, 0, 0, 0, 0x16, 4, 0, 0, 0x42, 0xf6, 1, 0, 13, 0, 0, 0, 10, 0, 0, 0}), 4, 12, 4},
    Case{DocumentEncoding::UTF32BE,
         bytes({0, 0, 0xfe, 0xff, 0, 0, 0, 0x41, 0, 0, 4, 0x16, 0, 1, 0xf6, 0x42, 0, 0, 0, 13, 0, 0, 0, 10}), 4, 12,
         4}};
  const auto canonical = bytes({0x41, 0xd0, 0x96, 0xf0, 0x9f, 0x99, 0x82, 13, 10});

  for (const auto &test : cases) {
    CAPTURE(static_cast<int>(test.encoding));

    RawInput raw(test.raw);
    auto input =
      take(CodeDecodedInput::create(raw, makeBudget(), makeDisk(), {.policy = DocumentDecodePolicy::STRICT_MODE}));

    CHECK(raw.trackedEnd == test.raw.size());
    CHECK(raw.largestRead <= CodeDecodedInput::RAW_PAGE_BYTES);
    CHECK(input.encoding() == test.encoding);
    CHECK(input.bomLength() == test.bom);
    CHECK_FALSE(input.bomMismatch());
    CHECK(input.size() == canonical.size());
    CHECK(input.rawSize() == test.raw.size());
    raw.tracking = false;

    CHECK(readAll(input) == canonical);

    for (std::uint64_t offset = 3; offset < 7; ++offset) {
      expectPosition(take(input.locateCanonical(offset)), 3, test.smile, 4, test.smileLength);
    }

    for (std::uint64_t offset = test.smile; offset < test.smile + test.smileLength; ++offset) {
      expectPosition(take(input.locateSource(offset)), 3, test.smile, 4, test.smileLength);
    }

    expectPosition(take(input.locateSource(0)), 0, test.bom, 1,
                   test.encoding == DocumentEncoding::UTF8                                                    ? 1
                   : test.encoding == DocumentEncoding::UTF16LE || test.encoding == DocumentEncoding::UTF16BE ? 2
                                                                                                              : 4);
    expectPosition(take(input.locateCanonical(input.size())), input.size(), input.rawSize(), 0, 0);
    expectPosition(take(input.locateSource(input.rawSize())), input.size(), input.rawSize(), 0, 0);

    auto lines = take(input.takeLineIndex());

    CHECK(lines.lineCount() == 2);
    CHECK(take(lines.lineStart(1)) == canonical.size());
    CHECK(input.takeLineIndex().error() == SourceError::CLOSED);
    CHECK_FALSE(input.failure());
  }
}

TEST_CASE("legacy codepages preserve scalar mappings independently of UTF8 byte lengths") {
  const auto cp1251 = bytes({0x41, 0xc6, 13, 10});
  const auto cp1252 = bytes({0x41, 0x80, 0xe9, 10});

  for (const auto encoding : {DocumentEncoding::WINDOWS1251, DocumentEncoding::WINDOWS1252}) {
    const auto &text = encoding == DocumentEncoding::WINDOWS1251 ? cp1251 : cp1252;
    RawInput raw(text);
    auto input = take(CodeDecodedInput::create(raw, makeBudget(), makeDisk(), {.explicitEncoding = encoding}));

    raw.tracking = false;

    if (encoding == DocumentEncoding::WINDOWS1251) {
      CHECK(readAll(input) == bytes({0x41, 0xd0, 0x96, 13, 10}));
      expectPosition(take(input.locateCanonical(2)), 1, 1, 2, 1);
    } else {
      CHECK(readAll(input) == bytes({0x41, 0xe2, 0x82, 0xac, 0xc3, 0xa9, 10}));
      expectPosition(take(input.locateCanonical(3)), 1, 1, 3, 1);
      expectPosition(take(input.locateSource(2)), 4, 2, 2, 1);
    }
  }
}

TEST_CASE("coarse mappings restore decoder boundaries across raw and canonical page seams") {
  // Each Cyrillic character uses one raw byte and two canonical UTF-8 bytes.
  const std::string text(3 * CodeDecodedInput::RAW_PAGE_BYTES + 19, static_cast<char>(0xc6));
  RawInput raw(text);
  auto budget = makeBudget();
  auto disk = makeDisk();
  auto input = take(
    CodeDecodedInput::create(raw, budget, disk, {.explicitEncoding = DocumentEncoding::WINDOWS1251, .workLimit = 17}));
  const auto indexedReads = raw.reads;
  const auto expected = bytes({0xd0, 0x96, 0xd0, 0x96, 0xd0, 0x96});

  CHECK(raw.trackedEnd == text.size());
  CHECK(indexedReads == 4);
  CHECK(input.size() == 2 * text.size());
  CHECK(disk->usedBytes() < 256);
  raw.tracking = false;

  for (const auto offset : {std::uint64_t{8190}, std::uint64_t{16384}, std::uint64_t{32770}, std::uint64_t{2}}) {
    std::array<std::byte, 6> output{};

    REQUIRE(input.read(offset, output, {}));
    CHECK(std::memcmp(output.data(), expected.data(), output.size()) == 0);
    expectPosition(take(input.locateCanonical(offset + 1)), offset, offset / 2, 2, 1);
    expectPosition(take(input.locateSource(offset / 2)), offset, offset / 2, 2, 1);
  }

  std::array<std::byte, 5> inside{};

  REQUIRE(input.read(16385, inside, {}));
  CHECK(inside == std::array{std::byte{0x96}, std::byte{0xd0}, std::byte{0x96}, std::byte{0xd0}, std::byte{0x96}});
  CHECK(raw.largestRead <= CodeDecodedInput::RAW_PAGE_BYTES);
}

TEST_CASE("UTF16 surrogate pair crossing a raw page decodes and maps as one scalar") {
  std::string text;

  for (std::size_t index = 0; index < CodeDecodedInput::RAW_PAGE_BYTES / 2 - 1; ++index) {
    text += bytes({0x41, 0});
  }

  text += bytes({0x3d, 0xd8, 0x42, 0xde, 0x42, 0});

  RawInput raw(text);
  auto input = take(CodeDecodedInput::create(
    raw, makeBudget(), makeDisk(),
    {.explicitEncoding = DocumentEncoding::UTF16LE, .policy = DocumentDecodePolicy::STRICT_MODE, .workLimit = 3}));
  constexpr auto CANONICAL = CodeDecodedInput::RAW_PAGE_BYTES / 2 - 1;

  CHECK(raw.trackedEnd == text.size());
  raw.tracking = false;

  expectPosition(take(input.locateCanonical(CANONICAL + 2)), CANONICAL, CodeDecodedInput::RAW_PAGE_BYTES - 2, 4, 4);
  expectPosition(take(input.locateSource(CodeDecodedInput::RAW_PAGE_BYTES)), CANONICAL,
                 CodeDecodedInput::RAW_PAGE_BYTES - 2, 4, 4);

  std::array<std::byte, 4> output{};

  REQUIRE(input.read(CANONICAL, output, {}));
  CHECK(output == std::array{std::byte{0xf0}, std::byte{0x9f}, std::byte{0x99}, std::byte{0x82}});
}

TEST_CASE("explicit encoding keeps a conflicting BOM as data") {
  const auto text = bytes({0xef, 0xbb, 0xbf, 0x41});
  RawInput raw(text);
  auto input =
    take(CodeDecodedInput::create(raw, makeBudget(), makeDisk(), {.explicitEncoding = DocumentEncoding::WINDOWS1252}));

  raw.tracking = false;

  CHECK(input.bomLength() == 0);
  CHECK(input.bomMismatch());
  CHECK(readAll(input) == bytes({0xc3, 0xaf, 0xc2, 0xbb, 0xc2, 0xbf, 0x41}));
  expectPosition(take(input.locateSource(0)), 0, 0, 2, 1);
}

TEST_CASE("malformed replacement retains exact raw subpart mapping and strict diagnostics") {
  const auto text = bytes({0xe2, 0x82});
  RawInput raw(text);

  SUBCASE("one final replacement works even without a pre-EOF origin checkpoint") {
    auto input = take(CodeDecodedInput::create(raw, makeBudget(), makeDisk(), {.hint = DocumentEncoding::UTF8}));

    raw.tracking = false;

    CHECK(readAll(input) == bytes({0xef, 0xbf, 0xbd}));
    expectPosition(take(input.locateSource(1)), 0, 0, 3, 2);
    expectPosition(take(input.locateCanonical(2)), 0, 0, 3, 2);
  }

  SUBCASE("strict mode returns the decoder's original raw interval") {
    const auto rejected = CodeDecodedInput::create(
      raw, makeBudget(), makeDisk(), {.hint = DocumentEncoding::UTF8, .policy = DocumentDecodePolicy::STRICT_MODE});

    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().code == SourceError::INVALID_REPLY);
    REQUIRE(rejected.error().decoding);
    CHECK(rejected.error().decoding->status == DocumentDecodeStatus::MALFORMED);
    CHECK(rejected.error().decoding->errorOffset == 0);
    CHECK(rejected.error().decoding->errorLength == 2);
  }
}

TEST_CASE("rejectNul applies to decoded scalars including UTF16 encoding zeros") {
  const auto text = bytes({0x41, 0, 0, 0, 0x42, 0});
  RawInput raw(text);
  const auto rejected = CodeDecodedInput::create(
    raw, makeBudget(), makeDisk(),
    {.explicitEncoding = DocumentEncoding::UTF16LE, .policy = DocumentDecodePolicy::REPLACE, .rejectNul = true});

  REQUIRE_FALSE(rejected);
  CHECK(rejected.error().code == SourceError::INVALID_REPLY);
  REQUIRE(rejected.error().decoding);
  CHECK(rejected.error().decoding->status == DocumentDecodeStatus::MALFORMED);
  CHECK(rejected.error().decoding->errorOffset == 2);
  CHECK(rejected.error().decoding->errorLength == 2);
}

TEST_CASE("empty and BOM-only inputs project EOF without source reads after indexing") {
  for (const auto text : {std::string{}, bytes({0xef, 0xbb, 0xbf}), bytes({0xff, 0xfe})}) {
    RawInput raw(text);
    auto input = take(CodeDecodedInput::create(raw, makeBudget(), makeDisk(), {.hint = DocumentEncoding::UTF8}));
    const auto reads = raw.reads;

    raw.tracking = false;

    CHECK(input.size() == 0);
    REQUIRE(input.read(0, {}, {}));
    expectPosition(take(input.locateCanonical(0)), 0, text.size(), 0, 0);
    expectPosition(take(input.locateSource(0)), 0, text.size(), 0, 0);
    CHECK(raw.reads == reads);

    auto lines = take(input.takeLineIndex());

    CHECK(lines.lineCount() == 1);
    CHECK(take(lines.lineStart(0)) == 0);
  }
}

TEST_CASE("same-pass CR LF CRLF line index uses canonical offsets") {
  const auto text = bytes({0xc6, 13, 10, 0xc6, 13, 0xc6, 10, 13});
  RawInput raw(text);
  auto input =
    take(CodeDecodedInput::create(raw, makeBudget(), makeDisk(), {.explicitEncoding = DocumentEncoding::WINDOWS1251}));
  const auto reads = raw.reads;
  auto lines = take(input.takeLineIndex());

  CHECK(lines.lineCount() == 5);
  CHECK(take(lines.lineStart(0)) == 0);
  CHECK(take(lines.lineStart(1)) == 4);
  CHECK(take(lines.lineStart(2)) == 7);
  CHECK(take(lines.lineStart(3)) == 10);
  CHECK(take(lines.lineStart(4)) == 11);
  CHECK(raw.reads == reads);
}

TEST_CASE("decoder unsupported and unresolved choices retain typed diagnostics") {
  const std::string text = "A";
  RawInput raw(text);
  DocumentDecoderOptions options;

  SUBCASE("unresolved") {
  }

  SUBCASE("escape policy") {
    options.hint = DocumentEncoding::UTF8;
    options.policy = DocumentDecodePolicy::ESCAPE;
  }

  SUBCASE("zero work limit") {
    options.hint = DocumentEncoding::UTF8;
    options.workLimit = 0;
  }

  const auto rejected = CodeDecodedInput::create(raw, makeBudget(), makeDisk(), options);

  REQUIRE_FALSE(rejected);
  CHECK(rejected.error().code == SourceError::UNSUPPORTED);
  REQUIRE(rejected.error().decoding);
}

TEST_CASE("cancel quota and raw failures retire all staged credits") {
  const std::string text(CodeDecodedInput::RAW_PAGE_BYTES + 13, 'A');
  RawInput raw(text);
  auto budget = makeBudget();
  auto disk = makeDisk();
  const auto baseline = budget->usage();
  std::stop_source cancellation;

  SUBCASE("prior cancellation") {
    cancellation.request_stop();
  }

  SUBCASE("cancellation raised during source read") {
    raw.cancelAfterRead = &cancellation;
  }

  SUBCASE("raw read failure") {
    raw.failure = SourceError::IO_ERROR;
  }

  SUBCASE("quota cannot hold first mapping and line record") {
    disk = makeDisk(16);
  }

  const auto rejected =
    CodeDecodedInput::create(raw, budget, disk, {.hint = DocumentEncoding::UTF8}, cancellation.get_token());

  REQUIRE_FALSE(rejected);
  CHECK(budget->usage().bytes == baseline.bytes);
  CHECK(budget->usage().pages == baseline.pages);
  CHECK(disk->usedBytes() == 0);
}

TEST_CASE("later source error remains first failure and move retains ownership") {
  const std::string text(CodeDecodedInput::RAW_PAGE_BYTES + 13, 'A');
  RawInput raw(text);
  auto budget = makeBudget();
  auto disk = makeDisk();
  const auto baseline = budget->usage();

  {
    auto original = take(CodeDecodedInput::create(raw, budget, disk, {.hint = DocumentEncoding::UTF8}));
    auto input = std::move(original);
    std::array<std::byte, 1> output{std::byte{99}};

    CHECK(original.size() == 0);
    CHECK(original.read(0, {}, {}).error() == SourceError::CLOSED);
    CHECK(original.takeLineIndex().error() == SourceError::CLOSED);
    raw.tracking = false;
    raw.failure = SourceError::REVISION_CHANGED;
    CHECK(input.read(0, output, {}).error() == SourceError::REVISION_CHANGED);
    raw.failure = SourceError::IO_ERROR;
    CHECK(input.locateCanonical(0).error() == SourceError::REVISION_CHANGED);
    CHECK(input.takeLineIndex().error() == SourceError::REVISION_CHANGED);
    REQUIRE(input.failure());
    CHECK(input.failure()->code == SourceError::REVISION_CHANGED);
    CHECK(output.front() == std::byte{99});
  }

  CHECK(budget->usage().bytes == baseline.bytes);
  CHECK(budget->usage().pages == baseline.pages);
  CHECK(disk->usedBytes() == 0);
}

TEST_CASE("new independent projection can reset only transient completed-input failures") {
  const std::string text(CodeDecodedInput::RAW_PAGE_BYTES + 13, 'A');
  RawInput raw(text);
  auto input = take(CodeDecodedInput::create(raw, makeBudget(), makeDisk(), {.hint = DocumentEncoding::UTF8}));
  std::array<std::byte, 3> output{std::byte{99}, std::byte{99}, std::byte{99}};

  raw.tracking = false;
  CHECK_FALSE(input.resetTransientFailure());

  SUBCASE("cancelled projection does not invalidate completed mapping") {
    std::stop_source cancellation;

    cancellation.request_stop();

    CHECK(input.read(0, output, cancellation.get_token()).error() == SourceError::CANCELLED);
    CHECK(input.read(0, output, {}).error() == SourceError::CANCELLED);
    REQUIRE(input.failure());
    CHECK(input.failure()->code == SourceError::CANCELLED);
    CHECK(input.resetTransientFailure());
  }

  SUBCASE("busy projection can retry only at the explicit next-request boundary") {
    raw.failure = SourceError::WOULD_BLOCK;

    CHECK(input.read(0, output, {}).error() == SourceError::WOULD_BLOCK);
    raw.failure.reset();
    CHECK(input.read(0, output, {}).error() == SourceError::WOULD_BLOCK);
    CHECK(input.resetTransientFailure());
  }

  CHECK_FALSE(input.failure());
  CHECK_FALSE(input.resetTransientFailure());
  REQUIRE(input.read(0, output, {}));
  CHECK(std::ranges::all_of(output, [](std::byte value) {
    return value == std::byte{'A'};
  }));

  auto lines = take(input.takeLineIndex());

  CHECK(lines.lineCount() == 1);
  CHECK(take(lines.lineStart(0)) == 0);
}

TEST_CASE("transient reset never clears fatal input failure or revives a moved owner") {
  const std::string text = "ABC";
  RawInput raw(text);
  auto input = take(CodeDecodedInput::create(raw, makeBudget(), makeDisk(), {.hint = DocumentEncoding::UTF8}));
  std::array<std::byte, 1> output{std::byte{99}};

  raw.tracking = false;

  SUBCASE("native IO error") {
    raw.failure = SourceError::IO_ERROR;

    CHECK(input.read(0, output, {}).error() == SourceError::IO_ERROR);
    CHECK_FALSE(input.resetTransientFailure());
    raw.failure.reset();
    CHECK(input.read(0, output, {}).error() == SourceError::IO_ERROR);
  }

  SUBCASE("invalid projection range") {
    CHECK(input.read(input.size(), output, {}).error() == SourceError::INVALID_ARGUMENT);
    CHECK_FALSE(input.resetTransientFailure());
    CHECK(input.read(0, output, {}).error() == SourceError::INVALID_ARGUMENT);
  }

  auto moved = std::move(input);

  CHECK_FALSE(input.resetTransientFailure());
  CHECK_FALSE(moved.resetTransientFailure());
  CHECK(output.front() == std::byte{99});
}

TEST_CASE("raw position projection clips a UTF16 surrogate anchor and omits BOM-only ranges") {
  const auto text = bytes({0xff, 0xfe, 0x41, 0, 0x3d, 0xd8, 0x42, 0xde, 0x42, 0});
  RawInput raw(text);
  auto input = take(CodeDecodedInput::create(raw, makeBudget(), makeDisk(), {}));
  std::array<CodeInputPosition, 4> output{};
  const auto indexedReads = raw.reads;

  raw.tracking = false;

  const auto bomOnly = take(input.projectPositions(0, 2, output));

  CHECK(bomOnly.produced == 0);
  CHECK(bomOnly.nextSourceOffset == 2);
  CHECK(bomOnly.complete);
  CHECK(raw.reads == indexedReads);

  const auto empty = take(input.projectPositions(10, 10, {}));

  CHECK(empty.produced == 0);
  CHECK(empty.nextSourceOffset == 10);
  CHECK(empty.complete);
  CHECK(raw.reads == indexedReads);

  const auto partialScalar = take(input.projectPositions(5, 7, output));

  CHECK(partialScalar.produced == 1);
  CHECK(partialScalar.nextSourceOffset == 7);
  CHECK(partialScalar.complete);
  expectPosition(output[0], 1, 4, 4, 4);
}

TEST_CASE("one-record position resumptions match a full finite projection without duplicate scalars") {
  const auto text = bytes({0xff, 0xfe, 0x41, 0, 0x3d, 0xd8, 0x42, 0xde, 0x42, 0});
  RawInput raw(text);
  auto input = take(CodeDecodedInput::create(raw, makeBudget(), makeDisk(), {}));
  std::array<CodeInputPosition, 8> full{};

  raw.tracking = false;

  const auto all = take(input.projectPositions(0, text.size(), full));

  REQUIRE(all.produced == 3);
  CHECK(all.complete);
  expectPosition(full[0], 0, 2, 1, 2);
  expectPosition(full[1], 1, 4, 4, 4);
  expectPosition(full[2], 5, 8, 1, 2);

  std::uint64_t cursor = 0;

  for (std::size_t index = 0; index < all.produced; ++index) {
    std::array<CodeInputPosition, 1> one{};
    const auto part = take(input.projectPositions(cursor, text.size(), one));

    REQUIRE(part.produced == 1);
    CHECK(part.nextSourceOffset > cursor);
    CHECK(part.complete == (index + 1 == all.produced));
    expectPosition(one[0], full[index].canonicalOffset, full[index].sourceOffset, full[index].canonicalLength,
                   full[index].sourceLength);
    cursor = part.nextSourceOffset;
  }

  CHECK(cursor == text.size());
}

TEST_CASE("cancelled position projection latches until an explicit new-request reset") {
  const std::string text = "ABC";
  RawInput raw(text);
  auto input = take(CodeDecodedInput::create(raw, makeBudget(), makeDisk(), {.hint = DocumentEncoding::UTF8}));
  std::stop_source cancellation;
  std::array<CodeInputPosition, 4> output{};

  cancellation.request_stop();
  raw.tracking = false;

  CHECK(input.projectPositions(0, text.size(), output, cancellation.get_token()).error() == SourceError::CANCELLED);
  CHECK(input.projectPositions(0, text.size(), output).error() == SourceError::CANCELLED);
  CHECK(input.resetTransientFailure());

  const auto complete = take(input.projectPositions(0, text.size(), output));

  CHECK(complete.produced == text.size());
  CHECK(complete.complete);
  CHECK(complete.nextSourceOffset == text.size());
}
