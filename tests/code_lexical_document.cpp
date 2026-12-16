// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "../src/text/code_lexical_document.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <doctest.h>
#include <expected>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>

namespace {
using portals::SourceBudget;
using portals::SourceBudgetOptions;
using portals::SourceError;
using portals::detail::CodeCanonicalInput;
using portals::detail::CodeLexicalAbort;
using portals::detail::CodeLexicalDocument;
using portals::detail::CodeScratchBudget;
using portals::detail::CodeStyleStore;

inline constexpr auto PAGE_BYTES = CodeLexicalDocument::INPUT_PAGE_BYTES;

template <class T> T take(std::expected<T, SourceError> value) {
  REQUIRE(value);

  return std::move(*value);
}

std::shared_ptr<SourceBudget> makeSourceBudget() {
  return take(SourceBudget::create(SourceBudgetOptions{.maxBytes = 256 * 1024}));
}

std::shared_ptr<CodeScratchBudget> makeDiskBudget() {
  return take(CodeScratchBudget::create(256 * 1024));
}

/** Finite test-only input. The surrounding test owns the immutable bytes and
 * optional stop_source longer than the document; no span escapes read(). */
class FixtureInput final : public CodeCanonicalInput {
public:
  explicit FixtureInput(std::string_view text) : text_(text) {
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

    std::memcpy(destination.data(), text_.data() + static_cast<std::size_t>(offset), destination.size());

    if (cancelAfterRead) {
      cancelAfterRead->request_stop();
    }

    return {};
  }

  std::size_t reads{};
  std::size_t largestRead{};
  std::optional<SourceError> failure;
  std::stop_source *cancelAfterRead{};

private:
  std::string_view text_;
};

std::uint8_t styleValue(char style) noexcept {
  return static_cast<std::uint8_t>(static_cast<unsigned char>(style));
}
} // namespace

TEST_CASE("canonical UTF8 characters and relative positions cross the input cache seam") {
  // U+1F642 straddles the 8192-byte boundary, followed by U+00E9 and U+0416.
  const std::string text = std::string(PAGE_BYTES - 1, 'a') + "\xf0\x9f\x99\x82" + "\xc3\xa9" + "\xd0\x96" + "Z" +
                           std::string(PAGE_BYTES + 17, 'q');
  FixtureInput input(text);
  auto budget = makeSourceBudget();
  auto disk = makeDiskBudget();
  auto document = take(CodeLexicalDocument::create(input, budget, disk));
  constexpr auto SMILE = static_cast<Sci_Position>(PAGE_BYTES - 1);
  constexpr auto E_ACUTE = SMILE + 4;
  constexpr auto ZHE = E_ACUTE + 2;
  constexpr auto ASCII_Z = ZHE + 2;
  Sci_Position width = 99;

  CHECK(document.CodePage() == 65001);
  CHECK_FALSE(document.IsDBCSLeadByte(static_cast<char>(0xf0)));
  CHECK(document.Length() == static_cast<Sci_Position>(text.size()));
  CHECK(document.GetCharacterAndWidth(SMILE, &width) == 0x1f642);
  CHECK(width == 4);
  CHECK(document.GetCharacterAndWidth(E_ACUTE, &width) == 0xe9);
  CHECK(width == 2);
  CHECK(document.GetCharacterAndWidth(ZHE, &width) == 0x416);
  CHECK(width == 2);
  CHECK(document.GetCharacterAndWidth(ASCII_Z, &width) == 'Z');
  CHECK(width == 1);
  CHECK(document.GetCharacterAndWidth(SMILE, nullptr) == 0x1f642);
  CHECK(document.GetRelativePosition(SMILE, 1) == E_ACUTE);
  CHECK(document.GetRelativePosition(SMILE, 2) == ZHE);
  CHECK(document.GetRelativePosition(SMILE, 3) == ASCII_Z);
  CHECK(document.GetRelativePosition(ASCII_Z, -1) == ZHE);
  CHECK(document.GetRelativePosition(ASCII_Z, -2) == E_ACUTE);
  CHECK(document.GetRelativePosition(ASCII_Z, -3) == SMILE);
  CHECK(document.GetRelativePosition(SMILE, -1) == SMILE - 1);
  CHECK(document.GetRelativePosition(0, -1) == -1);
  CHECK(document.GetRelativePosition(document.Length(), 1) == -1);
  CHECK(document.GetRelativePosition(-1, 0) == -1);
  CHECK(document.GetRelativePosition(document.Length() + 1, 0) == -1);
  CHECK(document.GetRelativePosition(0, std::numeric_limits<Sci_Position>::min()) == -1);
  CHECK(document.GetCharacterAndWidth(-1, &width) == 0);
  CHECK(width == 1);
  CHECK(document.GetCharacterAndWidth(document.Length(), &width) == 0);
  CHECK(width == 1);

  std::array<char, 12> window{};

  document.GetCharRange(window.data(), SMILE - 2, static_cast<Sci_Position>(window.size()));

  const std::array expected{'a',
                            'a',
                            static_cast<char>(0xf0),
                            static_cast<char>(0x9f),
                            static_cast<char>(0x99),
                            static_cast<char>(0x82),
                            static_cast<char>(0xc3),
                            static_cast<char>(0xa9),
                            static_cast<char>(0xd0),
                            static_cast<char>(0x96),
                            'Z',
                            'q'};

  CHECK(window == expected);
  CHECK(input.largestRead <= PAGE_BYTES);
  CHECK_FALSE(document.failure());
  REQUIRE(document.flush());
}

TEST_CASE("CRLF lone CR LF and trailing empty lines preserve canonical byte boundaries") {
  const std::string text = std::string(PAGE_BYTES - 1, 'x') + "\r\none\rtwo\n\t  three\r";
  FixtureInput input(text);
  auto budget = makeSourceBudget();
  auto disk = makeDiskBudget();
  auto document = take(CodeLexicalDocument::create(input, budget, disk));
  constexpr auto CR = static_cast<Sci_Position>(PAGE_BYTES - 1);
  constexpr auto LINE_ONE = CR + 2;
  constexpr auto LINE_TWO = LINE_ONE + 4;
  constexpr auto LINE_THREE = LINE_TWO + 4;
  constexpr auto EMPTY_TAIL = LINE_THREE + 9;

  CHECK(document.LineStart(0) == 0);
  CHECK(document.LineEnd(0) == CR);
  CHECK(document.LineFromPosition(CR) == 0);
  CHECK(document.LineFromPosition(CR + 1) == 0);
  CHECK(document.LineStart(1) == LINE_ONE);
  CHECK(document.LineEnd(1) == LINE_ONE + 3);
  CHECK(document.LineStart(2) == LINE_TWO);
  CHECK(document.LineEnd(2) == LINE_TWO + 3);
  CHECK(document.LineStart(3) == LINE_THREE);
  CHECK(document.LineEnd(3) == LINE_THREE + 8);
  CHECK(document.LineStart(4) == EMPTY_TAIL);
  CHECK(document.LineEnd(4) == EMPTY_TAIL);
  CHECK(document.Length() == EMPTY_TAIL);
  CHECK(document.LineFromPosition(LINE_ONE) == 1);
  CHECK(document.LineFromPosition(LINE_TWO) == 2);
  CHECK(document.LineFromPosition(LINE_THREE) == 3);
  CHECK(document.LineFromPosition(EMPTY_TAIL) == 4);
  CHECK(document.LineFromPosition(EMPTY_TAIL + 17) == 4);
  CHECK(document.LineFromPosition(-1) == 0);
  CHECK(document.LineStart(-1) == 0);
  CHECK(document.LineEnd(-1) == 0);
  CHECK(document.LineStart(std::numeric_limits<Sci_Position>::max()) == EMPTY_TAIL);
  CHECK(document.LineEnd(std::numeric_limits<Sci_Position>::max()) == EMPTY_TAIL);
  CHECK(document.GetLineIndentation(3) == 6);
  CHECK(document.GetLineIndentation(4) == 0);
  CHECK(document.SetLineState(3, -17) == 0);
  CHECK(document.GetLineState(3) == -17);
  CHECK(document.SetLevel(3, 0x2401) == 0x400);
  CHECK(document.GetLevel(3) == 0x2401);
  CHECK(document.SetLineState(-1, 11) == 0);
  CHECK(document.GetLineState(-1) == 0);
  CHECK(document.SetLevel(-1, 99) == 0x400);
  CHECK(document.GetLevel(-1) == 0x400);
  CHECK(input.largestRead <= PAGE_BYTES);
  REQUIRE(document.flush());
}

TEST_CASE("lone CR followed by an ordinary byte at the cache seam starts the next line") {
  const std::string text = std::string(PAGE_BYTES - 1, 'x') + "\rB\n";
  FixtureInput input(text);
  auto document = take(CodeLexicalDocument::create(input, makeSourceBudget(), makeDiskBudget()));
  constexpr auto LINE_ONE = static_cast<Sci_Position>(PAGE_BYTES);

  CHECK(document.LineEnd(0) == LINE_ONE - 1);
  CHECK(document.LineStart(1) == LINE_ONE);
  CHECK(document.LineEnd(1) == LINE_ONE + 1);
  CHECK(document.LineFromPosition(LINE_ONE) == 1);
  CHECK(document.LineStart(2) == LINE_ONE + 2);
  CHECK(document.LineEnd(2) == document.Length());
  CHECK(document.LineFromPosition(document.Length()) == 2);
}

TEST_CASE("finite character windows safely use sentinel bytes outside the signed range") {
  const std::string text = "ABC";
  FixtureInput input(text);
  auto document = take(CodeLexicalDocument::create(input, makeSourceBudget(), makeDiskBudget()));
  std::array<char, 10> guarded;

  guarded.fill('!');
  document.GetCharRange(guarded.data() + 1, -2, 8);

  const std::array expected{'!', '\0', '\0', 'A', 'B', 'C', '\0', '\0', '\0', '!'};

  CHECK(guarded == expected);
  guarded.fill('!');
  document.GetCharRange(guarded.data() + 1, std::numeric_limits<Sci_Position>::min(), 8);
  CHECK(guarded.front() == '!');
  CHECK(guarded.back() == '!');
  CHECK(std::ranges::all_of(std::span(guarded).subspan(1, 8), [](char value) {
    return value == '\0';
  }));
  guarded.fill('!');
  document.GetCharRange(guarded.data() + 1, std::numeric_limits<Sci_Position>::max(), 8);
  CHECK(guarded.front() == '!');
  CHECK(guarded.back() == '!');
  CHECK(std::ranges::all_of(std::span(guarded).subspan(1, 8), [](char value) {
    return value == '\0';
  }));
  guarded.fill('!');
  document.GetCharRange(guarded.data() + 1, 0, -1);
  document.GetCharRange(guarded.data() + 1, 0, 0);
  document.GetCharRange(nullptr, 0, 8);
  CHECK(std::ranges::all_of(guarded, [](char value) {
    return value == '!';
  }));
  CHECK_FALSE(document.failure());
}

TEST_CASE("styles support page crossing and backward corrections without source copies") {
  const std::string text(2 * PAGE_BYTES + 7, 'x');
  FixtureInput input(text);
  auto document = take(CodeLexicalDocument::create(input, makeSourceBudget(), makeDiskBudget()));
  constexpr auto START = static_cast<Sci_Position>(PAGE_BYTES - 3);
  std::array<std::byte, 12> actual{};

  CHECK(document.StyleAt(-1) == 0);
  CHECK(document.StyleAt(document.Length()) == 0);
  REQUIRE(document.readStyles(START, actual));
  CHECK(std::ranges::all_of(actual, [](std::byte value) {
    return value == std::byte{0};
  }));
  document.StartStyling(START);
  REQUIRE(document.SetStyleFor(10, static_cast<char>(201)));
  document.StartStyling(START + 2);

  const std::array patch{static_cast<char>(128), static_cast<char>(7), static_cast<char>(255), static_cast<char>(9)};

  REQUIRE(document.SetStyles(static_cast<Sci_Position>(patch.size()), patch.data()));
  REQUIRE(document.flush());
  REQUIRE(document.readStyles(START, actual));

  const std::array expected{std::byte{201}, std::byte{201}, std::byte{128}, std::byte{7},
                            std::byte{255}, std::byte{9},   std::byte{201}, std::byte{201},
                            std::byte{201}, std::byte{201}, std::byte{0},   std::byte{0}};

  CHECK(actual == expected);
  CHECK(styleValue(document.StyleAt(START + 2)) == 128);
  CHECK(styleValue(document.StyleAt(START + 4)) == 255);
  CHECK(document.readStyles(static_cast<std::uint64_t>(document.Length()), actual).error() ==
        SourceError::INVALID_ARGUMENT);
  document.StartStyling(document.Length());
  CHECK(document.SetStyles(0, nullptr));
  CHECK(document.SetStyleFor(0, 7));
  CHECK_FALSE(document.failure());
}

TEST_CASE("invalid style callbacks fail their document and never accept subsequent output") {
  const std::string text = "valid source";
  FixtureInput input(text);
  auto document = take(CodeLexicalDocument::create(input, makeSourceBudget(), makeDiskBudget()));

  SUBCASE("negative starting offset") {
    document.StartStyling(-1);
  }

  SUBCASE("start beyond captured source") {
    document.StartStyling(document.Length() + 1);
  }

  SUBCASE("negative run") {
    CHECK_FALSE(document.SetStyleFor(-1, 3));
  }

  SUBCASE("run beyond captured source") {
    document.StartStyling(document.Length() - 1);
    CHECK_FALSE(document.SetStyleFor(2, 3));
  }

  SUBCASE("null nonempty explicit styles") {
    CHECK_FALSE(document.SetStyles(1, nullptr));
  }

  REQUIRE(document.failure());
  CHECK(*document.failure() == SourceError::INVALID_ARGUMENT);
  CHECK_FALSE(document.SetStyleFor(1, 4));

  std::array<std::byte, 1> output{std::byte{99}};

  CHECK(document.readStyles(0, output).error() == SourceError::INVALID_ARGUMENT);
  CHECK(output.front() == std::byte{99});
  CHECK(document.flush().error() == SourceError::INVALID_ARGUMENT);
}

TEST_CASE("source callback failure keeps its first typed cause despite vendor status") {
  const std::string text(2 * PAGE_BYTES + 13, 'x');
  FixtureInput input(text);
  auto document = take(CodeLexicalDocument::create(input, makeSourceBudget(), makeDiskBudget()));
  std::array<char, 5> window{};
  const auto indexedReads = input.reads;

  input.failure = SourceError::REVISION_CHANGED;
  CHECK_THROWS_AS(document.GetCharRange(window.data(), 0, static_cast<Sci_Position>(window.size())), CodeLexicalAbort);
  REQUIRE(document.failure());
  CHECK(*document.failure() == SourceError::REVISION_CHANGED);
  CHECK(input.reads == indexedReads + 1);
  document.SetErrorStatus(1);
  document.SetErrorStatus(2);
  input.failure = SourceError::IO_ERROR;
  CHECK(document.errorStatus() == 1);
  CHECK_THROWS_AS(document.GetCharRange(window.data(), PAGE_BYTES, static_cast<Sci_Position>(window.size())),
                  CodeLexicalAbort);
  CHECK(input.reads == indexedReads + 1);
  CHECK(*document.failure() == SourceError::REVISION_CHANGED);
  CHECK_FALSE(document.SetStyleFor(1, 3));

  std::array<std::byte, 1> styles{std::byte{99}};

  CHECK(document.readStyles(0, styles).error() == SourceError::REVISION_CHANGED);
  CHECK(styles.front() == std::byte{99});
  CHECK(document.flush().error() == SourceError::REVISION_CHANGED);
}

TEST_CASE("creation rejects prior cancellation and returns source indexing failure") {
  const std::string text(PAGE_BYTES + 13, 'x');
  FixtureInput input(text);
  auto budget = makeSourceBudget();
  auto disk = makeDiskBudget();
  const auto baseline = budget->usage();

  SUBCASE("pre-cancelled source performs no read or scratch admission") {
    std::stop_source cancellation;

    cancellation.request_stop();

    CHECK(CodeLexicalDocument::create(input, budget, disk, cancellation.get_token()).error() == SourceError::CANCELLED);
    CHECK(input.reads == 0);
  }

  SUBCASE("index source error returns its cause and retires staged storage") {
    input.failure = SourceError::IO_ERROR;

    CHECK(CodeLexicalDocument::create(input, budget, disk).error() == SourceError::IO_ERROR);
    CHECK(input.reads == 1);
  }

  CHECK(budget->usage().bytes == baseline.bytes);
  CHECK(budget->usage().pages == baseline.pages);
  CHECK(disk->usedBytes() == 0);
}

TEST_CASE("cancellation raised inside a source callback unwinds before accepting its bytes") {
  const std::string text(2 * PAGE_BYTES + 13, 'x');
  FixtureInput input(text);
  std::stop_source cancellation;
  auto document =
    take(CodeLexicalDocument::create(input, makeSourceBudget(), makeDiskBudget(), cancellation.get_token()));
  const auto indexedReads = input.reads;
  std::array<char, 5> output{};

  input.cancelAfterRead = &cancellation;
  CHECK_THROWS_AS(document.GetCharRange(output.data(), 0, static_cast<Sci_Position>(output.size())), CodeLexicalAbort);
  REQUIRE(document.failure());
  CHECK(*document.failure() == SourceError::CANCELLED);
  CHECK(input.reads == indexedReads + 1);
  CHECK(std::ranges::all_of(output, [](char value) {
    return value == '\0';
  }));
  CHECK_THROWS_AS(document.StyleAt(0), CodeLexicalAbort);
  CHECK_FALSE(document.SetStyleFor(1, 5));

  std::array<std::byte, 1> styles{std::byte{99}};

  CHECK(document.readStyles(0, styles).error() == SourceError::CANCELLED);
  CHECK(styles.front() == std::byte{99});
  CHECK(document.flush().error() == SourceError::CANCELLED);
}

TEST_CASE("scratch quota refusal is a typed style failure and forbids exact output") {
  const std::string text(100, 'x');
  FixtureInput input(text);
  auto budget = makeSourceBudget();
  auto disk = take(CodeScratchBudget::create(CodeStyleStore::TRANSFER_BYTES + CodeStyleStore::DESCRIPTOR_BYTES));
  const auto baseline = budget->usage();

  {
    auto document = take(CodeLexicalDocument::create(input, budget, disk));

    // The quota fits one dense style page plus its descriptor, but the line
    // index already owns another 16 bytes. Mixed styles fail only on flush.
    const std::array<char, 2> mixed{1, 2};
    CHECK(document.SetStyles(static_cast<Sci_Position>(mixed.size()), mixed.data()));
    CHECK_FALSE(document.failure());
    CHECK(document.flush().error() == SourceError::WOULD_BLOCK);
    REQUIRE(document.failure());
    CHECK(*document.failure() == SourceError::WOULD_BLOCK);
    document.SetErrorStatus(2);
    CHECK(*document.failure() == SourceError::WOULD_BLOCK);
    CHECK_FALSE(document.SetStyleFor(1, 7));

    std::array<std::byte, 1> styles{std::byte{99}};

    CHECK(document.readStyles(0, styles).error() == SourceError::WOULD_BLOCK);
    CHECK(styles.front() == std::byte{99});
    CHECK(document.flush().error() == SourceError::WOULD_BLOCK);
  }

  CHECK(budget->usage().bytes == baseline.bytes);
  CHECK(budget->usage().pages == baseline.pages);
  CHECK(disk->usedBytes() == 0);
}
