// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "../src/text/code_syntax_fragment.hpp"
#include "../src/text/code_vendor_budget.hpp"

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

/** @brief Exercise all six lexical relations without a hidden allocation failure.
 * @tparam Left Actual left operand type, preserving literal-array deduction.
 * @tparam Right Actual right operand type, preserving literal-array deduction.
 * @param left Borrowed text operand; no converted CodeString is staged by this helper.
 * @param right Borrowed text operand; its owner outlives this call.
 * @param ordering Expected lexical order: negative, zero or positive.
 * @return Nothing; assert nonthrowing comparison and all six independent truth values.
 */
template <class Left, class Right> void checkStringRelations(const Left &left, const Right &right, int ordering) {
  std::optional<std::array<bool, 6>> observed;

  CHECK_NOTHROW((observed = std::array<bool, 6>{left == right, left != right, left<right, left <= right, left> right,
                                                left >= right}));
  REQUIRE(observed.has_value());
  CHECK((*observed)[0] == (ordering == 0));
  CHECK((*observed)[1] == (ordering != 0));
  CHECK((*observed)[2] == (ordering < 0));
  CHECK((*observed)[3] == (ordering <= 0));
  CHECK((*observed)[4] == (ordering > 0));
  CHECK((*observed)[5] == (ordering >= 0));
}

constexpr char METADATA_A[] = "profile-name-with-enough-bytes-to-force-heap-storage-and-no-lexical-budget-a";
constexpr char METADATA_B[] = "profile-name-with-enough-bytes-to-force-heap-storage-and-no-lexical-budget-b";
constexpr char METADATA_C[] = "profile-name-with-enough-bytes-to-force-heap-storage-and-no-lexical-budget-c";

/** @brief WordClassifier-shaped fixture with no default/copy construction route. */
struct NonDefaultValue {
  int value;               ///< Explicitly supplied state, preserved through element moves.
  CodeMap<int, int> names; ///< Fallible nested ownership, matching the relevant lexer shape.

  NonDefaultValue() = delete;

  /** @param initial Required initial state; never synthesized by empty vector construction. */
  explicit NonDefaultValue(int initial) : value(initial) {
  }

  NonDefaultValue(const NonDefaultValue &) = delete;
  NonDefaultValue &operator=(const NonDefaultValue &) = delete;
  NonDefaultValue(NonDefaultValue &&) = default;
  NonDefaultValue &operator=(NonDefaultValue &&) = default;
};

static_assert(!std::is_default_constructible_v<NonDefaultValue>);
static_assert(!std::is_copy_constructible_v<NonDefaultValue>);
static_assert(std::is_move_constructible_v<NonDefaultValue>);

#if defined(_MSVC_STL_VERSION) && defined(_ITERATOR_DEBUG_LEVEL) && _ITERATOR_DEBUG_LEVEL > 0
/** @brief Hold precisely the remaining budget so the next proxy allocation must fail. */
class FillWorkspace {
public:
  /** @param budget Live source workspace whose remaining charge is held through this test operation. */
  explicit FillWorkspace(std::shared_ptr<CodeAllocationBudget> budget) : budget_(std::move(budget)) {
    const auto remaining = budget_->capacity() - budget_->usedBytes();
    constexpr auto OVERHEAD = CodeAllocationBudget::BLOCK_ALLOWANCE + alignof(std::max_align_t);

    REQUIRE(remaining > OVERHEAD);
    bytes_ = remaining - OVERHEAD;
    auto storage = budget_->allocate(bytes_, alignof(std::max_align_t));

    REQUIRE(storage);
    storage_ = *storage;
    CHECK(budget_->usedBytes() == budget_->capacity());
  }

  /** @brief Release the test backing before relinquishing its budget owner. */
  ~FillWorkspace() {
    budget_->deallocate(storage_, bytes_, alignof(std::max_align_t));
  }

  FillWorkspace(const FillWorkspace &) = delete;
  FillWorkspace &operator=(const FillWorkspace &) = delete;

private:
  std::shared_ptr<CodeAllocationBudget> budget_;
  void *storage_{};
  std::size_t bytes_{};
};

static_assert(!std::is_nothrow_default_constructible_v<CodeString>);
static_assert(!std::is_nothrow_move_constructible_v<CodeString>);
static_assert(!std::is_nothrow_move_assignable_v<CodeString>);
static_assert(!std::is_nothrow_default_constructible_v<CodeVector<int>>);
static_assert(!std::is_nothrow_move_constructible_v<CodeVector<int>>);
static_assert(!std::is_nothrow_move_assignable_v<CodeVector<int>>);
static_assert(!std::is_nothrow_default_constructible_v<CodeMap<int, int>>);
static_assert(!std::is_nothrow_move_constructible_v<CodeMap<int, int>>);
static_assert(!std::is_nothrow_move_assignable_v<CodeMap<int, int>>);
static_assert(!std::is_nothrow_default_constructible_v<CodeSet<int>>);
static_assert(!std::is_nothrow_move_constructible_v<CodeSet<int>>);
static_assert(!std::is_nothrow_move_assignable_v<CodeSet<int>>);
#endif
} // namespace

TEST_CASE("ordinary metadata string comparisons never require a lexical allocation scope") {
  REQUIRE_FALSE(currentCodeAllocationBudget());
  const std::string first(METADATA_A), same(METADATA_B), last(METADATA_C);
  const std::string_view firstView(first), sameView(same), lastView(last);

  checkStringRelations(sameView, METADATA_B, 0);
  checkStringRelations(METADATA_B, sameView, 0);
  checkStringRelations(sameView, same, 0);
  checkStringRelations(same, sameView, 0);
  checkStringRelations(firstView, METADATA_B, -1);
  checkStringRelations(METADATA_B, firstView, 1);
  checkStringRelations(firstView, same, -1);
  checkStringRelations(same, firstView, 1);
  checkStringRelations(lastView, METADATA_B, 1);
  checkStringRelations(METADATA_B, lastView, -1);
  checkStringRelations(lastView, same, 1);
  checkStringRelations(same, lastView, -1);
  CHECK_FALSE(currentCodeAllocationBudget());
}

TEST_CASE("actual CodeString mixed comparisons preserve lexical ordering without further charges") {
  auto root = rootBudget();
  const auto baseline = root->usage();
  auto admitted = CodeAllocationBudget::create(root, 64 * 1024);

  REQUIRE(admitted);
  auto budget = std::move(*admitted);
  const std::string first(METADATA_A), same(METADATA_B), last(METADATA_C);
  const std::string_view firstView(first), sameView(same), lastView(last);

  {
    CodeAllocationScope scope(budget);
    const CodeString value(METADATA_B);
    const CodeString sameValue(METADATA_B), lowerValue(METADATA_A);
    const auto used = budget->usedBytes();
    const auto peak = budget->peakBytes();

    checkStringRelations(value, sameView, 0);
    checkStringRelations(sameView, value, 0);
    checkStringRelations(value, same, 0);
    checkStringRelations(same, value, 0);
    checkStringRelations(value, METADATA_B, 0);
    checkStringRelations(METADATA_B, value, 0);
    checkStringRelations(value, firstView, 1);
    checkStringRelations(firstView, value, -1);
    checkStringRelations(value, first, 1);
    checkStringRelations(first, value, -1);
    checkStringRelations(value, METADATA_A, 1);
    checkStringRelations(METADATA_A, value, -1);
    checkStringRelations(value, lastView, -1);
    checkStringRelations(lastView, value, 1);
    checkStringRelations(value, last, -1);
    checkStringRelations(last, value, 1);
    checkStringRelations(value, METADATA_C, -1);
    checkStringRelations(METADATA_C, value, 1);
    checkStringRelations(value, sameValue, 0);
    checkStringRelations(sameValue, value, 0);
    checkStringRelations(value, lowerValue, 1);
    checkStringRelations(lowerValue, value, -1);
    CHECK(budget->usedBytes() == used);
    CHECK(budget->peakBytes() == peak);
    CHECK_FALSE(budget->failure());
  }

  CHECK_FALSE(currentCodeAllocationBudget());
  CHECK(budget->usedBytes() == 0);
  CHECK_FALSE(budget->failure());
  budget.reset();
  checkBaseline(root, baseline);
}

TEST_CASE("private container values preserve concatenation substring Base adoption and moved-from reuse") {
  auto root = rootBudget();
  const auto baseline = root->usage();
  auto admitted = CodeAllocationBudget::create(root, 64 * 1024);

  REQUIRE(admitted);
  auto budget = std::move(*admitted);
  using StringBase = std::basic_string<char, std::char_traits<char>, CodeAllocator<char>>;
  using VectorBase = std::vector<int, CodeAllocator<int>>;

  {
    CodeAllocationScope scope(budget);
    CodeString prefix("alpha");
    CodeString joined = std::move(prefix) + "/omega";
    CodeString reversed = "prefix/" + CodeString("tail");
    CodeString pair = CodeString("left") + CodeString("right");
    CodeString chars = '[' + CodeString("body") + ']';

    CHECK(joined == "alpha/omega");
    CHECK(reversed == "prefix/tail");
    CHECK(pair == "leftright");
    CHECK(chars == "[body]");
    CodeString suffix = joined.substr(6);
    CodeString rvalueSuffix = CodeString("abcdef").substr(2, 3);

    CHECK(suffix == "omega");
    CHECK(rvalueSuffix == "cde");
    StringBase raw("base", CodeAllocator<char>{});
    CodeString adopted(std::move(raw));
    StringBase replacement("replacement", CodeAllocator<char>{});

    adopted = std::move(replacement);
    CHECK(adopted == "replacement");
    StringBase assigned("assigned", CodeAllocator<char>{});

    adopted.assign(std::move(assigned));
    CHECK(adopted == "assigned");
    auto *self = &adopted;

    adopted = std::move(*self);
#if defined(_MSVC_STL_VERSION) && defined(_ITERATOR_DEBUG_LEVEL) && _ITERATOR_DEBUG_LEVEL > 0
    CHECK(adopted == "assigned");
#endif
    adopted.assign("reused");
    CHECK(adopted == "reused");
    CodeVector<int> values{1, 2, 3};
    CodeVector<int> moved(std::move(values));

    values.assign({4, 5});
    CHECK(values.size() == 2);
    CHECK(moved.size() == 3);
    VectorBase rawVector(3, 9, CodeAllocator<int>{});
    CodeVector<int> adoptedVector(std::move(rawVector));
    VectorBase replacementVector(2, 7, CodeAllocator<int>{});

    adoptedVector = std::move(replacementVector);
    CHECK(adoptedVector.size() == 2);
    CHECK(adoptedVector.front() == 7);
    auto *vectorSelf = &adoptedVector;

    adoptedVector = std::move(*vectorSelf);
#if defined(_MSVC_STL_VERSION) && defined(_ITERATOR_DEBUG_LEVEL) && _ITERATOR_DEBUG_LEVEL > 0
    CHECK(adoptedVector.size() == 2);
#endif
    adoptedVector.assign({9, 8});
    CHECK(adoptedVector.size() == 2);
    CHECK(adoptedVector.front() == 9);
  }

  CHECK(budget->usedBytes() == 0);
  CHECK_FALSE(budget->failure());
  budget.reset();
  checkBaseline(root, baseline);
}

TEST_CASE("D preview at the observed 8352-byte factory boundary returns roles or a typed limit") {
  auto root = rootBudget();
  const auto baseline = root->usage();
  const std::u32string text = U"return 42; // bounded\n";
  const auto fixture = fixedWidthScalars(text, 0, 1);
  CodeSyntaxPreviewOptions options;

  options.language = findCodeLanguage("d");
  options.lexerBytes = 8352;
  std::array<CodeSyntaxRun, 32> output{};
  std::optional<std::expected<CodeSyntaxProjection, CodeSyntaxFailure>> result;

  CHECK_NOTHROW(result.emplace(previewCodeSyntax(fixture.scalars, root, options, output)));
  REQUIRE(result.has_value());

  if (*result) {
    REQUIRE((*result)->complete);
    const auto runs = std::span(output).first((*result)->produced);

    expectCoverage(runs, 0, fixture.end);
    expectRawRole(runs, fixture, text, U"return", "syntax.keyword");
    expectRawRole(runs, fixture, text, U"42", "syntax.number");
    expectRawRole(runs, fixture, text, U"// bounded", "syntax.comment");
  } else {
    CHECK(result->error().source.code == SourceError::PAGE_TOO_LARGE);
  }

  checkBaseline(root, baseline);
}

TEST_CASE("empty private vectors do not default-construct or copy their nondefault move-only elements") {
  auto root = rootBudget();
  const auto baseline = root->usage();
  auto admitted = CodeAllocationBudget::create(root, 64 * 1024);

  REQUIRE(admitted);
  auto budget = std::move(*admitted);

  {
    CodeAllocationScope scope(budget);
    CodeVector<NonDefaultValue> first;
    CodeVector<NonDefaultValue> explicitOwner(CodeAllocator<NonDefaultValue>{});

    CHECK(first.empty());
    CHECK(explicitOwner.empty());
    first.emplace_back(7);
    first.back().names.emplace(1, 2);
    explicitOwner.emplace_back(42);
    first.emplace_back(8);
    REQUIRE(first.size() == 2);
    CHECK(first.front().value == 7);
    CHECK(first.front().names.at(1) == 2);
    CHECK(first.back().value == 8);
    CHECK(explicitOwner.front().value == 42);
    CodeVector<NonDefaultValue> moved(std::move(first));

    REQUIRE(moved.size() == 2);
    CHECK(moved.front().value == 7);
    CHECK(moved.front().names.at(1) == 2);
  }

  CHECK_FALSE(currentCodeAllocationBudget());
  CHECK(budget->usedBytes() == 0);
  CHECK_FALSE(budget->failure());
  budget.reset();
  checkBaseline(root, baseline);
}

#if defined(_MSVC_STL_VERSION) && defined(_ITERATOR_DEBUG_LEVEL) && _ITERATOR_DEBUG_LEVEL > 0
TEST_CASE("MSVC Debug private empty containers report rejected proxy admission without noexcept termination") {
  for (int kind = 0; kind < 8; ++kind) {
    INFO("container kind=", kind);
    auto root = rootBudget();
    const auto baseline = root->usage();
    auto admitted = CodeAllocationBudget::create(root, 1);

    REQUIRE(admitted);
    auto budget = std::move(*admitted);

    {
      CodeAllocationScope scope(budget);
      const auto construct = [&] {
        switch (kind) {
        case 0: {
          CodeString value;
          break;
        }
        case 1: {
          CodeString value(CodeAllocator<char>{});
          break;
        }
        case 2: {
          CodeVector<int> value;
          break;
        }
        case 3: {
          CodeVector<int> value(CodeAllocator<int>{});
          break;
        }
        case 4: {
          CodeMap<int, int> value;
          break;
        }
        case 5: {
          CodeSet<int> value;
          break;
        }
        case 6: {
          CodeVector<NonDefaultValue> value;
          break;
        }
        default: {
          CodeVector<NonDefaultValue> value(CodeAllocator<NonDefaultValue>{});
          break;
        }
        }
      };

      CHECK_THROWS_AS(construct(), std::bad_alloc);
    }

    CHECK(budget->usedBytes() == 0);
    CHECK(budget->failure() == SourceError::PAGE_TOO_LARGE);
    budget.reset();
    checkBaseline(root, baseline);
  }
}

TEST_CASE("MSVC Debug wrapper moves reject a missing proxy credit before changing source or destination") {
  for (int kind = 0; kind < 10; ++kind) {
    INFO("move kind=", kind);
    auto root = rootBudget();
    const auto baseline = root->usage();
    auto admitted = CodeAllocationBudget::create(root, 64 * 1024);
    auto otherAdmitted = CodeAllocationBudget::create(root, 64 * 1024);

    REQUIRE(admitted);
    REQUIRE(otherAdmitted);
    auto budget = std::move(*admitted);
    auto other = std::move(*otherAdmitted);
    using StringBase = std::basic_string<char, std::char_traits<char>, CodeAllocator<char>>;
    using VectorBase = std::vector<int, CodeAllocator<int>>;

    {
      CodeAllocationScope scope(budget);
      CodeString text("source");
      StringBase rawText("raw source", CodeAllocator<char>{});
      CodeVector<int> values{1, 2, 3};
      VectorBase rawValues(3, 7, CodeAllocator<int>{});
      CodeMap<int, int> map;
      CodeSet<int> set;

      map.emplace(1, 2);
      set.emplace(1);
      CodeString destination("destination", CodeAllocator<char>{});
      CodeVector<int> vectorDestination{4, 5};

      if (kind == 1 || kind == 4 || kind == 5 || kind == 7) {
        CodeAllocationScope foreign(other);
        CodeString foreignText("destination");
        CodeVector<int> foreignVector{4, 5};

        destination.swap(foreignText);
        vectorDestination.swap(foreignVector);
      }

      {
        FillWorkspace full(budget);
        const auto move = [&] {
          switch (kind) {
          case 0: {
            CodeString value(std::move(text));
            break;
          }
          case 1:
            destination = std::move(text);
            break;
          case 2: {
            CodeString value(std::move(rawText));
            break;
          }
          case 3: {
            CodeVector<int> value(std::move(values));
            break;
          }
          case 4:
            destination = std::move(rawText);
            break;
          case 5:
            destination.assign(std::move(rawText));
            break;
          case 6: {
            CodeVector<int> value(std::move(rawValues));
            break;
          }
          case 7:
            vectorDestination = std::move(values);
            break;
          case 8: {
            CodeMap<int, int> value(std::move(map));
            break;
          }
          default: {
            CodeSet<int> value(std::move(set));
            break;
          }
          }
        };

        CHECK_THROWS_AS(move(), std::bad_alloc);
        CHECK(text == "source");
        CHECK(rawText == "raw source");
        CHECK(destination == "destination");
        CHECK(values.size() == 3);
        CHECK(rawValues.size() == 3);
        CHECK(vectorDestination.size() == 2);
        CHECK(map.size() == 1);
        CHECK(set.size() == 1);
      }
    }

    CHECK(budget->usedBytes() == 0);
    CHECK(other->usedBytes() == 0);
    CHECK(budget->failure() == SourceError::PAGE_TOO_LARGE);
    CHECK_FALSE(other->failure());
    budget.reset();
    other.reset();
    checkBaseline(root, baseline);
  }
}
#endif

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

TEST_CASE("Markdown preview composes root fences with encoded offsets and finite resume") {
  const std::u32string text =
    U"# Heading\r```c++\rconst int n = 42;\r```\r~~~PyThOn\rreturn 17\r~~~~\r```bogus\rreturn 99\r```\r";
  const auto fixture = utf16Scalars(text, 1000);
  auto root = rootBudget();
  const auto baseline = root->usage();
  std::array<CodeSyntaxRun, 128> runs{};
  CodeSyntaxPreviewOptions options{.language = findCodeLanguage("markdown")};
  auto preview = previewCodeSyntaxFragment(fixture.scalars, root, options, runs);
  REQUIRE(preview);
  REQUIRE(preview->complete);
  auto view = std::span(runs).first(preview->produced);
  CHECK(roleAt(view, rawOffsetAt(fixture, text, U"const")) == "syntax.keyword");
  CHECK(roleAt(view, rawOffsetAt(fixture, text, U"42")) == "syntax.number");
  CHECK(roleAt(view, rawOffsetAt(fixture, text, U"return 17")) == "syntax.keyword");
  CHECK(roleAt(view, rawOffsetAt(fixture, text, U"17")) == "syntax.number");
  CHECK(roleAt(view, rawOffsetAt(fixture, text, U"99")) != "syntax.number");
  std::array<CodeSyntaxRun, 1> one{};
  options.projectionBegin = rawOffsetAt(fixture, text, U"return 17");
  auto resumed = previewCodeSyntaxFragment(fixture.scalars, root, options, one);
  REQUIRE(resumed);
  CHECK(one.front().role == "syntax.keyword");
  checkBaseline(root, baseline);
}

TEST_CASE("Overlong unknown fence language retains its boundary before a known block") {
  const auto text = U"```" + std::u32string(65, U'x') + U"\nconst unknown = 12;\n```\n```cpp\nconst known = 42;\n```\n";
  const auto fixture = utf16Scalars(text, 0);
  auto root = rootBudget();
  std::array<CodeSyntaxRun, 128> runs{};
  const auto result =
    previewCodeSyntaxFragment(fixture.scalars, root, {.language = findCodeLanguage("markdown")}, runs);
  REQUIRE(result);
  REQUIRE(result->complete);
  const auto view = std::span(runs).first(result->produced);
  CHECK(roleAt(view, rawOffsetAt(fixture, text, U"const unknown")) != "syntax.keyword");
  CHECK(roleAt(view, rawOffsetAt(fixture, text, U"const known")) == "syntax.keyword");
}
