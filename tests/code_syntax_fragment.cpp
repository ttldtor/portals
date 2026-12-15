// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "../src/text/code_syntax_fragment.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <doctest.h>

namespace {
using namespace portals;
using namespace portals::detail;

struct ScalarFixture {
  std::vector<DecodedScalar> scalars;
  std::uint64_t start{};
  std::uint64_t end{};
};

std::shared_ptr<SourceBudget> rootBudget(SourceBudgetOptions options = {}) {
  auto root = SourceBudget::create(options);
  REQUIRE(root.has_value());
  return *root;
}

void checkBaseline(const std::shared_ptr<SourceBudget> &root, const SourceBudgetUsage &baseline) {
  const auto usage = root->usage();
  CHECK(usage.bytes == baseline.bytes);
  CHECK(usage.pages == baseline.pages);
  CHECK(usage.work == baseline.work);
  CHECK(usage.consumers == baseline.consumers);
}

ScalarFixture utf16Scalars(std::u32string_view text, std::uint64_t startOffset) {
  ScalarFixture fixture;
  fixture.start = startOffset;
  auto offset = startOffset;
  for (const auto value : text) {
    const auto length = static_cast<std::uint8_t>(static_cast<std::uint32_t>(value) > 0xffffU ? 4 : 2);
    fixture.scalars.push_back(DecodedScalar{value, offset, length, false});
    offset += length;
  }
  fixture.end = offset;
  return fixture;
}

std::uint64_t rawOffsetAt(const ScalarFixture &fixture, std::u32string_view text, std::u32string_view needle) {
  const auto position = text.find(needle);
  REQUIRE(position != std::u32string_view::npos);
  auto offset = fixture.start;
  for (std::size_t index = 0; index != position; ++index)
    offset += fixture.scalars[index].byteLength;
  return offset;
}

std::string_view roleAt(std::span<const CodeSyntaxRun> runs, std::uint64_t offset) {
  for (const auto &run : runs)
    if (offset >= run.sourceOffset && offset < run.sourceOffset + run.sourceLength)
      return run.role;
  return {};
}

void checkUnchanged(const std::vector<DecodedScalar> &before, const std::vector<DecodedScalar> &after) {
  REQUIRE(before.size() == after.size());
  for (std::size_t index = 0; index != before.size(); ++index) {
    CHECK(before[index].scalar == after[index].scalar);
    CHECK(before[index].byteOffset == after[index].byteOffset);
    CHECK(before[index].byteLength == after[index].byteLength);
    CHECK(before[index].replacement == after[index].replacement);
  }
}

ScalarFixture fixedWidthScalars(std::u32string_view text, std::uint64_t startOffset, std::uint8_t width) {
  ScalarFixture fixture;

  fixture.start = startOffset;
  auto offset = startOffset;

  for (const auto value : text) {
    fixture.scalars.push_back({value, offset, width, false});
    offset += width;
  }

  fixture.end = offset;

  return fixture;
}

void expectRawRole(std::span<const CodeSyntaxRun> runs, const ScalarFixture &fixture, std::u32string_view text,
                   std::u32string_view lexeme, std::string_view expected) {
  const auto first = text.find(lexeme);

  REQUIRE(first != std::u32string_view::npos);

  for (auto index = first; index < first + lexeme.size(); ++index) {
    const auto &scalar = fixture.scalars[index];

    for (auto offset = scalar.byteOffset; offset < scalar.byteOffset + scalar.byteLength; ++offset) {
      INFO("raw offset=", offset, ", expected=", expected);
      CHECK(roleAt(runs, offset) == expected);
    }
  }
}

void expectCoverage(std::span<const CodeSyntaxRun> runs, std::uint64_t first, std::uint64_t end) {
  auto cursor = first;

  for (const auto &run : runs) {
    REQUIRE(run.sourceOffset == cursor);
    REQUIRE(run.sourceLength > 0);
    REQUIRE(run.sourceLength <= end - cursor);
    CHECK_FALSE(run.role.empty());
    cursor += run.sourceLength;
  }

  CHECK(cursor == end);
}
} // namespace

TEST_CASE("preview returns D roles over raw UTF-16-like original byte intervals") {
  const auto *profile = findCodeLanguage("D");
  REQUIRE(profile != nullptr);
  auto root = rootBudget();
  const auto baseline = root->usage();
  const std::u32string text = U"return \"\u0416\U0001F642\";\n/+ outer /+ nested +/ back +/\n42\n";
  auto fixture = utf16Scalars(text, 0x1200);
  const auto before = fixture.scalars;
  std::array<CodeSyntaxRun, 32> output{};
  CodeSyntaxFragmentOptions options;
  options.language = profile;
  const auto result = previewCodeSyntax(fixture.scalars, root, options, output);
  REQUIRE(result.has_value());
  CHECK(result->complete);
  CHECK(result->produced > 0);
  CHECK(result->produced <= output.size());
  CHECK(result->nextSourceOffset == fixture.end);
  CHECK(output[0].sourceOffset == fixture.start);
  const auto last = output[result->produced - 1];
  CHECK(last.sourceOffset + last.sourceLength == fixture.end);

  const auto runs = std::span<const CodeSyntaxRun>(output).first(result->produced);
  CHECK(roleAt(runs, rawOffsetAt(fixture, text, U"return")) == "syntax.keyword");
  CHECK(roleAt(runs, rawOffsetAt(fixture, text, U"\"\u0416\U0001F642\"")) == "syntax.string");
  CHECK(roleAt(runs, rawOffsetAt(fixture, text, U"\u0416")) == "syntax.string");
  CHECK(roleAt(runs, rawOffsetAt(fixture, text, U"/+ outer")) == "syntax.comment");
  CHECK(roleAt(runs, rawOffsetAt(fixture, text, U"nested")) == "syntax.comment");
  CHECK(roleAt(runs, rawOffsetAt(fixture, text, U"back")) == "syntax.comment");
  CHECK(roleAt(runs, rawOffsetAt(fixture, text, U"42")) == "syntax.number");

  checkUnchanged(before, fixture.scalars);
  checkBaseline(root, baseline);
}

TEST_CASE("preview accepts a cold fragment whose raw offsets exceed 4 GiB") {
  const auto *profile = findCodeLanguage("d");
  REQUIRE(profile != nullptr);
  auto root = rootBudget();
  const auto baseline = root->usage();
  const std::u32string text = U"return 42";
  constexpr std::uint64_t COLD_START = 0x1'2345'6789ULL;
  static_assert(COLD_START > std::numeric_limits<std::uint32_t>::max());
  auto fixture = utf16Scalars(text, COLD_START);
  std::array<CodeSyntaxRun, 8> output{};
  CodeSyntaxFragmentOptions options;
  options.language = profile;
  const auto result = previewCodeSyntax(fixture.scalars, root, options, output);
  REQUIRE(result.has_value());
  CHECK(result->complete);
  CHECK(result->nextSourceOffset == fixture.end);
  CHECK(output[0].sourceOffset == COLD_START);
  const auto runs = std::span<const CodeSyntaxRun>(output).first(result->produced);
  CHECK(roleAt(runs, rawOffsetAt(fixture, text, U"return")) == "syntax.keyword");
  CHECK(roleAt(runs, rawOffsetAt(fixture, text, U"42")) == "syntax.number");
  CHECK(output[result->produced - 1].sourceOffset + output[result->produced - 1].sourceLength == fixture.end);
  checkBaseline(root, baseline);
}

TEST_CASE("preview with one output cursor stops before the next unaccepted scalar and resumes") {
  const auto *profile = findCodeLanguage("d");
  REQUIRE(profile != nullptr);
  auto root = rootBudget();
  const auto baseline = root->usage();
  const std::u32string text = U"return \"\u0416\U0001F642\"";
  auto fixture = utf16Scalars(text, 64);
  CodeSyntaxFragmentOptions options;
  options.language = profile;
  std::array<CodeSyntaxRun, 1> one{};
  const auto first = previewCodeSyntax(fixture.scalars, root, options, one);
  REQUIRE(first.has_value());
  CHECK(first->produced == 1);
  CHECK_FALSE(first->complete);
  REQUIRE(fixture.scalars.size() > 6);
  CHECK(first->nextSourceOffset == fixture.scalars[6].byteOffset);
  CHECK(one[0].role == "syntax.keyword");
  CHECK(one[0].sourceOffset == fixture.start);
  CHECK(one[0].sourceLength == 12);

  std::array<CodeSyntaxRun, 8> rest{};
  options.projectionBegin = first->nextSourceOffset;
  const auto second = previewCodeSyntax(fixture.scalars, root, options, rest);
  REQUIRE(second.has_value());
  CHECK(second->complete);
  CHECK(second->nextSourceOffset == fixture.end);
  CHECK(second->produced > 0);
  CHECK(rest[0].sourceOffset == fixture.scalars[6].byteOffset);
  CHECK(rest[0].role == "syntax.normal");
  checkBaseline(root, baseline);
}

TEST_CASE("preview rejects canonical cap before reservation or I/O") {
  const auto *profile = findCodeLanguage("d");
  REQUIRE(profile != nullptr);
  auto root = rootBudget({.maxBytes = SourceBudget::ROOT_METADATA_BYTES});
  const auto baseline = root->usage();
  const std::u32string text = U"abcd";
  auto fixture = utf16Scalars(text, 100);
  CodeSyntaxFragmentOptions options;
  options.language = profile;
  options.maxCanonicalBytes = 3;
  std::array<CodeSyntaxRun, 4> output{};
  output[0] = CodeSyntaxRun{1, 2, "sentinel"};
  const auto result = previewCodeSyntax(fixture.scalars, root, options, output);
  REQUIRE_FALSE(result.has_value());
  CHECK(result.error().source.code == SourceError::INVALID_ARGUMENT);
  CHECK(output[0].role == "sentinel");
  checkBaseline(root, baseline);
}

TEST_CASE("preview validates profile, caps, decoded scalars and raw intervals") {
  const auto *profile = findCodeLanguage("d");
  REQUIRE(profile != nullptr);
  auto root = rootBudget();
  const auto baseline = root->usage();
  CodeSyntaxFragmentOptions validOptions;
  validOptions.language = profile;
  const std::u32string text = U"a";
  auto fixture = utf16Scalars(text, 10);
  std::array<CodeSyntaxRun, 4> output{};

  const auto invalid = [&](std::span<const DecodedScalar> input, std::shared_ptr<SourceBudget> budget,
                           CodeSyntaxFragmentOptions options, std::span<CodeSyntaxRun> target) {
    const auto result = previewCodeSyntax(input, std::move(budget), options, target);
    REQUIRE_FALSE(result.has_value());
    CHECK(result.error().source.code == SourceError::INVALID_ARGUMENT);
    checkBaseline(root, baseline);
  };

  invalid(fixture.scalars, {}, validOptions, output);
  const CodeLanguageProfile foreign{"d", "d"};
  auto foreignOptions = validOptions;
  foreignOptions.language = &foreign;
  invalid(fixture.scalars, root, foreignOptions, output);

  auto zeroCanonical = validOptions;
  zeroCanonical.maxCanonicalBytes = 0;
  invalid(fixture.scalars, root, zeroCanonical, output);
  auto zeroHeap = validOptions;
  zeroHeap.lexerBytes = 0;
  invalid(fixture.scalars, root, zeroHeap, output);
  auto zeroScratch = validOptions;
  zeroScratch.scratchBytes = 0;
  invalid(fixture.scalars, root, zeroScratch, output);
  invalid(fixture.scalars, root, validOptions, {});

  const auto validateSingle = [&](DecodedScalar scalar) {
    std::array<DecodedScalar, 1> single{scalar};
    invalid(single, root, validOptions, output);
  };
  validateSingle(DecodedScalar{0xd800, 10, 2, false});
  validateSingle(DecodedScalar{0x110000, 10, 2, false});
  validateSingle(DecodedScalar{U'a', 10, 0, false});
  validateSingle(DecodedScalar{U'a', 10, 5, false});
  validateSingle(DecodedScalar{U'a', std::numeric_limits<std::uint64_t>::max(), 2, false});

  std::array<DecodedScalar, 2> discontinuous{
    DecodedScalar{U'a', 10, 2, false},
    DecodedScalar{U'b', 14, 2, false},
  };
  invalid(discontinuous, root, validOptions, output);

  std::array<DecodedScalar, 1> multibyte{DecodedScalar{0x0416, 10, 2, false}};
  auto tightCanonical = validOptions;
  tightCanonical.maxCanonicalBytes = 1;
  invalid(multibyte, root, tightCanonical, output);
}

TEST_CASE("preview reports typed heap/scratch failures and returns credits") {
  const auto *profile = findCodeLanguage("d");
  REQUIRE(profile != nullptr);
  auto root = rootBudget();
  const auto baseline = root->usage();
  const std::u32string text = U"return 42";
  auto fixture = utf16Scalars(text, 0);
  CodeSyntaxFragmentOptions options;
  options.language = profile;
  std::array<CodeSyntaxRun, 8> output{};

  options.lexerBytes = 1;
  const auto tinyHeap = previewCodeSyntax(fixture.scalars, root, options, output);
  REQUIRE_FALSE(tinyHeap.has_value());
  CHECK(tinyHeap.error().source.code == SourceError::PAGE_TOO_LARGE);
  checkBaseline(root, baseline);

  options = CodeSyntaxFragmentOptions{};
  options.language = profile;
  options.scratchBytes = 1;
  const auto tinyScratch = previewCodeSyntax(fixture.scalars, root, options, output);
  REQUIRE_FALSE(tinyScratch.has_value());
  CHECK(tinyScratch.error().source.code == SourceError::PAGE_TOO_LARGE);
  checkBaseline(root, baseline);

  options = CodeSyntaxFragmentOptions{};
  options.language = profile;
  const auto success = previewCodeSyntax(fixture.scalars, root, options, output);
  REQUIRE(success.has_value());
  CHECK(success->complete);
  checkBaseline(root, baseline);
}

TEST_CASE("empty preview succeeds without allocation or I/O") {
  const auto *profile = findCodeLanguage("d");
  REQUIRE(profile != nullptr);
  auto root = rootBudget({.maxBytes = SourceBudget::ROOT_METADATA_BYTES});
  const auto baseline = root->usage();
  CodeSyntaxFragmentOptions options;
  options.language = profile;
  const auto result = previewCodeSyntax({}, root, options, {});
  REQUIRE(result.has_value());
  CHECK(result->produced == 0);
  CHECK(result->nextSourceOffset == 0);
  CHECK(result->complete);
  checkBaseline(root, baseline);
}

TEST_CASE("preview pre-cancel returns CANCELLED without modifying output or credits") {
  const auto *profile = findCodeLanguage("d");
  REQUIRE(profile != nullptr);
  auto root = rootBudget();
  const auto baseline = root->usage();
  auto fixture = utf16Scalars(U"return 42", 0);
  CodeSyntaxFragmentOptions options;
  options.language = profile;
  std::array<CodeSyntaxRun, 8> output{};
  output[0] = CodeSyntaxRun{5, 6, "sentinel"};
  std::stop_source source;
  source.request_stop();
  const auto result = previewCodeSyntax(fixture.scalars, root, options, output, source.get_token());
  REQUIRE_FALSE(result.has_value());
  CHECK(result.error().source.code == SourceError::CANCELLED);
  CHECK(output[0].role == "sentinel");
  checkBaseline(root, baseline);
}

TEST_CASE("preview fragment EOF comment context remains documented preview only") {
  const auto *profile = findCodeLanguage("d");
  REQUIRE(profile != nullptr);
  auto root = rootBudget();
  const auto baseline = root->usage();
  const std::u32string text = U"/+ open comment";
  auto fixture = utf16Scalars(text, 0x2000);
  std::array<CodeSyntaxRun, 8> output{};
  CodeSyntaxFragmentOptions options;
  options.language = profile;
  const auto result = previewCodeSyntax(fixture.scalars, root, options, output);
  REQUIRE(result.has_value());
  CHECK(result->complete);
  const auto runs = std::span<const CodeSyntaxRun>(output).first(result->produced);
  // Local one-shot Lex(0, fragmentEOF) preview context only; an omitted prefix
  // could change nesting/string context and this is never an EXACT claim.
  CHECK(roleAt(runs, rawOffsetAt(fixture, text, U"open")) == "syntax.comment");
  CHECK(result->nextSourceOffset == fixture.end);
  checkBaseline(root, baseline);
}

TEST_CASE("preview output1 preserves the original Python interpolation context") {
  auto root = rootBudget();
  const auto baseline = root->usage();
  const std::u32string text = U"f\"head {value + 1} tail\"";
  const auto fixture = utf16Scalars(text, std::uint64_t{1} << 34);
  CodeSyntaxFragmentOptions options{.language = findCodeLanguage("python")};
  std::array<CodeSyntaxRun, 64> full{};
  const auto result = previewCodeSyntax(fixture.scalars, root, options, full);
  REQUIRE(result);
  REQUIRE(result->complete);
  const auto reference = std::span(full).first(result->produced);
  CHECK(roleAt(reference, rawOffsetAt(fixture, text, U"tail")) == "syntax.string");
  std::vector<CodeSyntaxRun> resumed;
  auto cursor = fixture.start;
  for (std::size_t step = 0; cursor < fixture.end && step <= fixture.scalars.size(); ++step) {
    options.projectionBegin = cursor;
    std::array<CodeSyntaxRun, 1> one{};
    const auto next = previewCodeSyntax(fixture.scalars, root, options, one);
    REQUIRE(next);
    REQUIRE(next->nextSourceOffset > cursor);
    resumed.insert(resumed.end(), one.begin(), one.begin() + next->produced);
    cursor = next->nextSourceOffset;
  }
  REQUIRE(cursor == fixture.end);
  for (auto offset = fixture.start; offset < fixture.end; ++offset)
    CHECK(roleAt(resumed, offset) == roleAt(reference, offset));
  options.projectionBegin = fixture.start + 1;
  std::array<CodeSyntaxRun, 64> clipped{};
  const auto partial = previewCodeSyntax(fixture.scalars, root, options, clipped);
  REQUIRE(partial);
  CHECK(clipped.front().sourceOffset == fixture.start + 1);
  CHECK(clipped.front().sourceLength == full.front().sourceLength - 1);
  options.projectionBegin = fixture.end + 1;
  const auto invalid = previewCodeSyntax(fixture.scalars, root, options, clipped);
  REQUIRE_FALSE(invalid);
  CHECK(invalid.error().source.code == SourceError::INVALID_ARGUMENT);
  checkBaseline(root, baseline);
}

TEST_CASE("native MySQL preview colors executable wrappers ALTER and REPLACE without vendor style bits") {
  const std::u32string text = U"/*!40000 ALTER TABLE orders DISABLE KEYS */;\nREPLACE INTO orders VALUES (7,'x');";
  const auto fixture = fixedWidthScalars(text, 0, 1);
  const auto original = fixture.scalars;
  auto root = rootBudget();
  const auto baseline = root->usage();
  CodeSyntaxFragmentOptions options{.language = findCodeLanguage("mysql")};

  // The native path needs no scratch file, even when the physical quota could
  // not hold one generic style/index record.
  options.scratchBytes = 1;
  std::array<CodeSyntaxRun, 64> output{};
  const auto result = previewCodeSyntax(fixture.scalars, root, options, output);

  REQUIRE(result);
  REQUIRE(result->complete);
  const auto runs = std::span(output).first(result->produced);

  expectCoverage(runs, fixture.start, fixture.end);
  expectRawRole(runs, fixture, text, U"/*!40000", "syntax.comment");
  expectRawRole(runs, fixture, text, U"*/", "syntax.comment");

  for (const auto keyword : {U"ALTER", U"TABLE", U"REPLACE", U"INTO", U"VALUES"})
    expectRawRole(runs, fixture, text, keyword, "syntax.keyword");

  expectRawRole(runs, fixture, text, U"orders", "syntax.identifier");
  expectRawRole(runs, fixture, text, U"7", "syntax.number");
  expectRawRole(runs, fixture, text, U"'x'", "syntax.string");
  checkUnchanged(original, fixture.scalars);
  checkBaseline(root, baseline);
}

TEST_CASE("native SQL previews preserve UTF16 UTF32 raw intervals and selected dialect") {
  const std::u32string text = U"SELECT \"name\", '\u0416\U0001F642', 42; -- comment\r\n";
  constexpr std::uint64_t START = (std::uint64_t{1} << 34) + 32;
  auto root = rootBudget();
  const auto baseline = root->usage();

  for (const auto &fixture : {utf16Scalars(text, START), fixedWidthScalars(text, START, 4)}) {
    for (const auto profile : {"sql", "mysql"}) {
      INFO("profile=", profile);
      CodeSyntaxFragmentOptions options{.language = findCodeLanguage(profile)};
      std::array<CodeSyntaxRun, 64> output{};
      const auto result = previewCodeSyntax(fixture.scalars, root, options, output);

      REQUIRE(result);
      REQUIRE(result->complete);
      const auto runs = std::span(output).first(result->produced);

      expectCoverage(runs, fixture.start, fixture.end);
      expectRawRole(runs, fixture, text, U"SELECT", "syntax.keyword");
      expectRawRole(runs, fixture, text, U"'\u0416\U0001F642'", "syntax.string");
      expectRawRole(runs, fixture, text, U"42", "syntax.number");
      expectRawRole(runs, fixture, text, U"-- comment", "syntax.comment");
      expectRawRole(runs, fixture, text, U"\"name\"",
                    std::string_view(profile) == "sql" ? "syntax.identifier" : "syntax.string");
      checkBaseline(root, baseline);
    }
  }
}

TEST_CASE("native MySQL output1 resumes the whole original executable-comment fragment and clips partial scalars") {
  const std::u32string text =
    U"/*!40000 ALTER TABLE orders DISABLE KEYS */;\nREPLACE INTO orders VALUES (7,'x\U0001F642');";
  const auto fixture = utf16Scalars(text, std::uint64_t{1} << 35);
  auto root = rootBudget();
  const auto baseline = root->usage();
  CodeSyntaxFragmentOptions options{.language = findCodeLanguage("mysql")};
  std::array<CodeSyntaxRun, 128> full{};
  const auto result = previewCodeSyntax(fixture.scalars, root, options, full);

  REQUIRE(result);
  REQUIRE(result->complete);
  const auto reference = std::span(full).first(result->produced);
  std::vector<CodeSyntaxRun> resumed;
  auto cursor = fixture.start;

  for (std::size_t step = 0; cursor < fixture.end && step <= fixture.scalars.size(); ++step) {
    options.projectionBegin = cursor;
    std::array<CodeSyntaxRun, 1> one{};
    const auto next = previewCodeSyntax(fixture.scalars, root, options, one);

    REQUIRE(next);
    REQUIRE(next->produced == 1);
    REQUIRE(next->nextSourceOffset > cursor);
    resumed.insert(resumed.end(), one.begin(), one.begin() + next->produced);
    cursor = next->nextSourceOffset;
  }

  REQUIRE(cursor == fixture.end);
  expectCoverage(resumed, fixture.start, fixture.end);

  for (auto offset = fixture.start; offset < fixture.end; ++offset)
    CHECK(roleAt(resumed, offset) == roleAt(reference, offset));

  const auto begin = rawOffsetAt(fixture, text, U"\U0001F642") + 1;

  options.projectionBegin = begin;
  std::array<CodeSyntaxRun, 128> clipped{};
  const auto partial = previewCodeSyntax(fixture.scalars, root, options, clipped);

  REQUIRE(partial);
  REQUIRE(partial->complete);
  const auto runs = std::span(clipped).first(partial->produced);

  REQUIRE_FALSE(runs.empty());
  CHECK(runs.front().sourceOffset == begin);
  CHECK(runs.front().role == "syntax.string");
  expectCoverage(runs, begin, fixture.end);

  for (auto offset = begin; offset < fixture.end; ++offset)
    CHECK(roleAt(runs, offset) == roleAt(reference, offset));

  checkBaseline(root, baseline);
}

TEST_CASE("native SQL preview drains work limits and more than one fixed token-run batch") {
  std::u32string text(5000, U' ');

  for (unsigned index = 0; index < 100; ++index)
    text += U"SELECT 7,'x';\n";

  const auto fixture = fixedWidthScalars(text, (std::uint64_t{1} << 33) + 17, 1);
  auto root = rootBudget();
  const auto baseline = root->usage();
  CodeSyntaxFragmentOptions options{.language = findCodeLanguage("mysql")};
  std::array<CodeSyntaxRun, 1024> output{};
  const auto result = previewCodeSyntax(fixture.scalars, root, options, output);

  REQUIRE(result);
  REQUIRE(result->complete);
  CHECK(result->produced > 256);
  CHECK(result->nextSourceOffset == fixture.end);
  const auto runs = std::span(output).first(result->produced);

  expectCoverage(runs, fixture.start, fixture.end);

  for (auto offset = fixture.start; offset < fixture.start + 5000; ++offset)
    CHECK(roleAt(runs, offset) == "syntax.normal");

  const auto last = text.rfind(U"SELECT");

  REQUIRE(last != std::u32string::npos);

  for (std::size_t index = 0; index < 6; ++index)
    CHECK(roleAt(runs, fixture.start + last + index) == "syntax.keyword");

  CHECK(roleAt(runs, fixture.start + last + 7) == "syntax.number");
  CHECK(roleAt(runs, fixture.start + last + 9) == "syntax.string");
  checkBaseline(root, baseline);
}

TEST_CASE("native SQL preview rejects limits and cancellation and discards a prefix on late native failure") {
  const auto valid = fixedWidthScalars(U"SELECT 7;", 0, 1);
  auto root = rootBudget();
  const auto baseline = root->usage();
  CodeSyntaxFragmentOptions options{.language = findCodeLanguage("mysql")};
  std::array<CodeSyntaxRun, 64> output{};

  output[0] = {1, 2, "sentinel"};
  options.lexerBytes = 1;
  const auto tiny = previewCodeSyntax(valid.scalars, root, options, output);

  REQUIRE_FALSE(tiny);
  CHECK(tiny.error().source.code == SourceError::PAGE_TOO_LARGE);
  CHECK(output[0].role == "sentinel");
  checkBaseline(root, baseline);
  options.lexerBytes = 1024 * 1024;
  auto minimalRoot = rootBudget({.maxBytes = SourceBudget::ROOT_METADATA_BYTES});
  const auto minimalBaseline = minimalRoot->usage();
  const auto busy = previewCodeSyntax(valid.scalars, minimalRoot, options, output);

  REQUIRE_FALSE(busy);
  CHECK(busy.error().source.code == SourceError::WOULD_BLOCK);
  CHECK(busy.error().source.budgetDemand.has_value());
  CHECK(output[0].role == "sentinel");
  checkBaseline(minimalRoot, minimalBaseline);
  std::stop_source source;

  source.request_stop();
  const auto cancelled = previewCodeSyntax(valid.scalars, root, options, output, source.get_token());

  REQUIRE_FALSE(cancelled);
  CHECK(cancelled.error().source.code == SourceError::CANCELLED);
  CHECK(output[0].role == "sentinel");

  const auto unsupported =
    fixedWidthScalars(U"SELECT 7;" + std::u32string(5000, U' ') + U"SET SQL_MODE='ANSI_QUOTES';", 32, 1);
  const auto failed = previewCodeSyntax(unsupported.scalars, root, options, output);

  REQUIRE_FALSE(failed);
  CHECK(failed.error().source.code == SourceError::UNSUPPORTED);
  CHECK(output[0].role.empty());
  checkBaseline(root, baseline);
  const auto fresh = previewCodeSyntax(valid.scalars, root, options, output);

  REQUIRE(fresh);
  CHECK(fresh->complete);
  checkBaseline(root, baseline);
}
