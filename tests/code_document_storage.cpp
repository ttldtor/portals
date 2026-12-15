// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "../src/text/code_document_storage.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <doctest.h>
#include <expected>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <utility>

namespace {
using portals::SourceBudget;
using portals::SourceBudgetOptions;
using portals::SourceError;
using portals::detail::CodeLineIndex;
using portals::detail::CodeScratchBudget;
using portals::detail::CodeScratchStore;
using portals::detail::CodeStyleStore;

template <class T> T take(std::expected<T, SourceError> value) {
  REQUIRE(value);

  return std::move(*value);
}

std::shared_ptr<SourceBudget> makeSourceBudget() {
  return take(SourceBudget::create(SourceBudgetOptions{.maxBytes = 256 * 1024}));
}

std::shared_ptr<CodeScratchBudget> makeDiskBudget(std::uint64_t bytes) {
  return take(CodeScratchBudget::create(bytes));
}

std::uint8_t valueOf(std::byte value) noexcept {
  return std::to_integer<std::uint8_t>(value);
}
} // namespace

TEST_CASE("line starts above 4GiB use small indexed records and exact boundary searches") {
  constexpr std::size_t TEST_PAGE_BYTES = 17;
  constexpr std::uint64_t FAR_START = 5ULL * 1024 * 1024 * 1024 + 17;
  constexpr auto MAX = std::numeric_limits<std::uint64_t>::max();
  auto budget = makeSourceBudget();
  auto disk = makeDiskBudget(5 * CodeLineIndex::RECORD_BYTES);
  const auto baseline = budget->usage();

  {
    auto index = take(CodeLineIndex::create(budget, disk, {.pageBytes = TEST_PAGE_BYTES}));

    CHECK(index.lineCount() == 0);
    CHECK(index.lineForPosition(0).error() == SourceError::ROW_NOT_FOUND);
    CHECK(index.lineStart(0).error() == SourceError::INVALID_ARGUMENT);
    CHECK(index.appendStart(1).error() == SourceError::INVALID_ARGUMENT);
    CHECK(disk->usedBytes() == 0);
    REQUIRE(index.appendStart(0));
    REQUIRE(index.appendStart(5));
    REQUIRE(index.appendStart(6));
    REQUIRE(index.appendStart(FAR_START));
    REQUIRE(index.appendStart(MAX));
    CHECK(index.lineCount() == 5);
    CHECK(disk->usedBytes() == 5 * CodeLineIndex::RECORD_BYTES);
    CHECK(index.appendStart(MAX).error() == SourceError::INVALID_ARGUMENT);
    CHECK(index.appendStart(4).error() == SourceError::INVALID_ARGUMENT);
    CHECK(take(index.lineForPosition(0)) == 0);
    CHECK(take(index.lineForPosition(4)) == 0);
    CHECK(take(index.lineForPosition(5)) == 1);
    CHECK(take(index.lineForPosition(6)) == 2);
    CHECK(take(index.lineForPosition(FAR_START - 1)) == 2);
    CHECK(take(index.lineForPosition(FAR_START)) == 3);
    CHECK(take(index.lineForPosition(MAX - 1)) == 3);
    CHECK(take(index.lineForPosition(MAX)) == 4);
    CHECK(take(index.lineStart(3)) == FAR_START);
    CHECK(take(index.lineStart(4)) == MAX);
    CHECK(index.lineStart(MAX).error() == SourceError::INVALID_ARGUMENT);
    CHECK(index.state(5).error() == SourceError::INVALID_ARGUMENT);
    CHECK(index.level(5).error() == SourceError::INVALID_ARGUMENT);
    CHECK(take(index.state(3)) == 0);
    CHECK(take(index.level(3)) == CodeLineIndex::DEFAULT_LEVEL);
    REQUIRE(index.setState(3, std::numeric_limits<std::int32_t>::min()));
    REQUIRE(index.setLevel(3, std::numeric_limits<std::int32_t>::max()));
    REQUIRE(index.setState(0, -7));
    REQUIRE(index.setLevel(0, -123));
    REQUIRE(index.flush());
    CHECK(take(index.state(3)) == std::numeric_limits<std::int32_t>::min());
    CHECK(take(index.level(3)) == std::numeric_limits<std::int32_t>::max());
    CHECK(take(index.lineStart(3)) == FAR_START);
    CHECK(take(index.state(0)) == -7);
    CHECK(take(index.level(0)) == -123);
    CHECK(index.setState(MAX, 1).error() == SourceError::INVALID_ARGUMENT);
    CHECK(index.setLevel(MAX, 1).error() == SourceError::INVALID_ARGUMENT);
    CHECK(index.lineCount() == 5);
    CHECK(budget->usage().bytes == baseline.bytes + CodeScratchStore::FIXED_CREDIT_BYTES + TEST_PAGE_BYTES);
    CHECK(budget->usage().pages == baseline.pages + 1);
  }

  CHECK(disk->usedBytes() == 0);
  CHECK(budget->usage().bytes == baseline.bytes);
  CHECK(budget->usage().pages == baseline.pages);
}

TEST_CASE("line record quota failure preserves committed index and move ownership") {
  auto budget = makeSourceBudget();
  auto disk = makeDiskBudget(2 * CodeLineIndex::RECORD_BYTES);
  const auto baseline = budget->usage();

  {
    auto first = take(CodeLineIndex::create(budget, disk, {.pageBytes = 7}));
    REQUIRE(first.appendStart(0));
    REQUIRE(first.appendStart(8));
    CHECK(first.appendStart(9).error() == SourceError::PAGE_TOO_LARGE);
    CHECK(first.lineCount() == 2);
    CHECK(take(first.lineStart(1)) == 8);

    auto second = std::move(first);

    CHECK(first.lineCount() == 0);
    CHECK(first.appendStart(0).error() == SourceError::CLOSED);
    CHECK(first.lineForPosition(0).error() == SourceError::CLOSED);
    CHECK(first.lineStart(0).error() == SourceError::CLOSED);
    CHECK(first.flush().error() == SourceError::CLOSED);
    CHECK(second.lineCount() == 2);
    CHECK(take(second.lineForPosition(99)) == 1);
    REQUIRE(second.setState(1, 123));
    CHECK(take(second.state(1)) == 123);
    CHECK(disk->usedBytes() == 2 * CodeLineIndex::RECORD_BYTES);
  }

  CHECK(disk->usedBytes() == 0);
  CHECK(budget->usage().bytes == baseline.bytes);
  CHECK(budget->usage().pages == baseline.pages);
}

TEST_CASE("paged styles preserve zero gaps backward restyles and unwritten tails") {
  constexpr auto MAX = std::numeric_limits<std::uint64_t>::max();
  auto budget = makeSourceBudget();
  constexpr auto PHYSICAL_QUOTA = CodeStyleStore::TRANSFER_BYTES + CodeStyleStore::DESCRIPTOR_BYTES;
  auto disk = makeDiskBudget(PHYSICAL_QUOTA);
  const auto baseline = budget->usage();

  {
    auto styles = take(CodeStyleStore::create(budget, disk, {.pageBytes = 16}));
    std::array<std::byte, 86> actual;

    actual.fill(std::byte{99});

    REQUIRE(styles.read(0, actual));
    CHECK(std::ranges::all_of(actual, [](std::byte value) {
      return value == std::byte{0};
    }));
    CHECK(styles.size() == 0);
    CHECK(disk->usedBytes() == 0);
    CHECK(take(styles.styleAt(MAX)) == 0);
    REQUIRE(styles.set(31, 40, 9));

    const std::array patch{std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}, std::byte{5}, std::byte{6}};

    REQUIRE(styles.write(14, patch));
    REQUIRE(styles.set(35, 7, 3));
    REQUIRE(styles.flush());
    REQUIRE(styles.read(0, actual));

    for (std::size_t position = 0; position < actual.size(); ++position) {
      auto expected = std::uint8_t{0};

      if (position >= 31 && position < 71) {
        expected = 9;
      }

      if (position >= 14 && position < 20) {
        expected = static_cast<std::uint8_t>(position - 13);
      }

      if (position >= 35 && position < 42) {
        expected = 3;
      }

      CHECK(valueOf(actual[position]) == expected);
      CHECK(take(styles.styleAt(position)) == expected);
    }

    CHECK(styles.size() == 71);
    CHECK(disk->usedBytes() == PHYSICAL_QUOTA);
    REQUIRE(styles.set(MAX, 0, 7));
    REQUIRE(styles.write(MAX, {}));
    REQUIRE(styles.read(MAX, {}));
    CHECK(styles.size() == 71);

    std::array<std::byte, 1> one{std::byte{91}};

    CHECK(styles.set(MAX, 1, 3).error() == SourceError::INVALID_ARGUMENT);
    CHECK(styles.write(MAX, one).error() == SourceError::INVALID_ARGUMENT);
    CHECK(styles.read(MAX, one).error() == SourceError::INVALID_ARGUMENT);
    CHECK(one.front() == std::byte{91});
    CHECK(styles.size() == 71);
    constexpr auto IMPOSSIBLE_OFFSET =
      CodeStyleStore::TRANSFER_BYTES * (PHYSICAL_QUOTA / CodeStyleStore::DESCRIPTOR_BYTES + 1);

    CHECK(styles.set(IMPOSSIBLE_OFFSET, 1, 4).error() == SourceError::PAGE_TOO_LARGE);
    CHECK(styles.write(IMPOSSIBLE_OFFSET, one).error() == SourceError::PAGE_TOO_LARGE);
    CHECK(styles.size() == 71);
  }

  CHECK(disk->usedBytes() == 0);
  CHECK(budget->usage().bytes == baseline.bytes);
  CHECK(budget->usage().pages == baseline.pages);
}

TEST_CASE("style transfer loops cross their fixed chunk and cache boundaries") {
  constexpr std::size_t EXTENT = 2 * CodeStyleStore::TRANSFER_BYTES + 37;
  auto budget = makeSourceBudget();
  auto disk = makeDiskBudget(3 * (CodeStyleStore::TRANSFER_BYTES + CodeStyleStore::DESCRIPTOR_BYTES));
  auto styles = take(CodeStyleStore::create(budget, disk, {.pageBytes = 257}));
  std::array<std::byte, EXTENT> input;
  std::array<std::byte, EXTENT> output{};

  for (std::size_t position = 0; position < input.size(); ++position) {
    input[position] = static_cast<std::byte>(position % 251);
  }

  REQUIRE(styles.write(13, input));
  REQUIRE(styles.read(13, output));
  CHECK(output == input);
  REQUIRE(styles.set(11, CodeStyleStore::TRANSFER_BYTES + 7, 255));
  CHECK(take(styles.styleAt(10)) == 0);
  CHECK(take(styles.styleAt(11)) == 255);
  CHECK(take(styles.styleAt(11 + CodeStyleStore::TRANSFER_BYTES + 6)) == 255);
  CHECK(take(styles.styleAt(11 + CodeStyleStore::TRANSFER_BYTES + 7)) ==
        valueOf(input[11 + CodeStyleStore::TRANSFER_BYTES + 7 - 13]));
  CHECK(styles.size() == EXTENT + 13);
}

TEST_CASE("cancelled style operations preserve staged extent and caller output") {
  auto budget = makeSourceBudget();
  auto disk = makeDiskBudget(4 * CodeStyleStore::TRANSFER_BYTES);
  auto styles = take(CodeStyleStore::create(budget, disk, {.pageBytes = 31}));
  std::stop_source cancellation;

  REQUIRE(styles.set(0, 10, 4));
  cancellation.request_stop();

  std::array<std::byte, 17> bytes;

  bytes.fill(std::byte{99});

  CHECK(styles.set(100, 4, 9, cancellation.get_token()).error() == SourceError::CANCELLED);
  CHECK(styles.write(100, bytes, cancellation.get_token()).error() == SourceError::CANCELLED);
  CHECK(styles.read(0, bytes, cancellation.get_token()).error() == SourceError::CANCELLED);
  CHECK(std::ranges::all_of(bytes, [](std::byte value) {
    return value == std::byte{99};
  }));
  CHECK(styles.size() == 10);
  CHECK(disk->usedBytes() == CodeStyleStore::DESCRIPTOR_BYTES);
  CHECK(take(styles.styleAt(9)) == 4);
  CHECK(take(styles.styleAt(10)) == 0);
}

TEST_CASE("aggregate physical quota refusal retains dirty styles for an admitted retry") {
  constexpr auto PHYSICAL_QUOTA = CodeStyleStore::TRANSFER_BYTES + CodeStyleStore::DESCRIPTOR_BYTES;
  auto budget = makeSourceBudget();
  auto disk = makeDiskBudget(PHYSICAL_QUOTA);
  const auto baseline = budget->usage();

  {
    auto styles = take(CodeStyleStore::create(budget, disk, {.pageBytes = 16}));
    std::optional<CodeStyleStore> competitor(take(CodeStyleStore::create(budget, disk, {.pageBytes = 16})));
    std::array<std::byte, CodeStyleStore::TRANSFER_BYTES> dense;

    for (std::size_t index = 0; index < dense.size(); ++index) {
      dense[index] = static_cast<std::byte>(index % 2);
    }

    REQUIRE(competitor->set(0, CodeStyleStore::TRANSFER_BYTES, 5));
    REQUIRE(competitor->flush());
    REQUIRE(styles.write(0, dense));
    CHECK(styles.flush().error() == SourceError::WOULD_BLOCK);
    CHECK(styles.size() == dense.size());
    CHECK(take(styles.styleAt(1)) == 1);
    CHECK(disk->usedBytes() == 2 * CodeStyleStore::DESCRIPTOR_BYTES);
    competitor.reset();

    REQUIRE(styles.flush());
    CHECK(disk->usedBytes() == PHYSICAL_QUOTA);

    auto moved = std::move(styles);

    CHECK(styles.size() == 0);
    CHECK(styles.set(0, 0, 1).error() == SourceError::CLOSED);
    CHECK(styles.write(0, {}).error() == SourceError::CLOSED);
    CHECK(styles.read(0, {}).error() == SourceError::CLOSED);
    CHECK(styles.styleAt(0).error() == SourceError::CLOSED);
    CHECK(styles.flush().error() == SourceError::CLOSED);
    CHECK(moved.size() == dense.size());
    CHECK(take(moved.styleAt(1)) == 1);
  }

  CHECK(disk->usedBytes() == 0);
  CHECK(budget->usage().bytes == baseline.bytes);
  CHECK(budget->usage().pages == baseline.pages);
}

TEST_CASE("line and style stores retain original create admission failures") {
  auto budget = makeSourceBudget();
  auto disk = makeDiskBudget(128);

  CHECK(CodeLineIndex::create({}, disk).error() == SourceError::INVALID_ARGUMENT);
  CHECK(CodeLineIndex::create(budget, {}).error() == SourceError::INVALID_ARGUMENT);
  CHECK(CodeStyleStore::create({}, disk).error() == SourceError::INVALID_ARGUMENT);
  CHECK(CodeStyleStore::create(budget, {}).error() == SourceError::INVALID_ARGUMENT);
  CHECK(CodeLineIndex::create(budget, disk, {.pageBytes = 0}).error() == SourceError::INVALID_ARGUMENT);
  CHECK(CodeStyleStore::create(budget, disk, {.pageBytes = 0}).error() == SourceError::INVALID_ARGUMENT);
}

TEST_CASE("impossible signed style extents reject before gap materialization") {
  constexpr auto MAX = std::numeric_limits<std::uint64_t>::max();
  auto budget = makeSourceBudget();
  auto disk = makeDiskBudget(MAX);
  auto styles = take(CodeStyleStore::create(budget, disk, {.pageBytes = 16}));

  CHECK(styles.set(CodeStyleStore::MAX_EXTENT_BYTES, 1, 7).error() == SourceError::PAGE_TOO_LARGE);
  CHECK(styles.set(MAX - 1, 1, 7).error() == SourceError::PAGE_TOO_LARGE);
  CHECK(styles.set(MAX - 1, 2, 7).error() == SourceError::INVALID_ARGUMENT);
  CHECK(styles.size() == 0);
  CHECK(disk->usedBytes() == 0);
}

TEST_CASE("sequential half-page uniform writes persist descriptors without dense payloads") {
  constexpr std::uint64_t LOGICAL_BYTES = 8 * 1024 * 1024;
  constexpr auto HALF_PAGE = CodeStyleStore::TRANSFER_BYTES / 2;
  constexpr auto PHYSICAL_BYTES = LOGICAL_BYTES / CodeStyleStore::TRANSFER_BYTES * CodeStyleStore::DESCRIPTOR_BYTES;
  auto budget = makeSourceBudget();
  auto disk = makeDiskBudget(PHYSICAL_BYTES);
  const auto baseline = budget->usage();

  {
    auto styles = take(CodeStyleStore::create(budget, disk));
    const auto admitted = budget->usage();

    for (std::uint64_t offset = 0; offset < LOGICAL_BYTES; offset += HALF_PAGE) {
      REQUIRE(styles.set(offset, HALF_PAGE, 7));
    }

    REQUIRE(styles.flush());
    CHECK(styles.size() == LOGICAL_BYTES);
    CHECK(disk->usedBytes() == PHYSICAL_BYTES);
    CHECK(budget->usage().bytes == admitted.bytes);
    CHECK(budget->usage().pages == admitted.pages);
    CHECK(take(styles.styleAt(0)) == 7);
    CHECK(take(styles.styleAt(HALF_PAGE)) == 7);
    CHECK(take(styles.styleAt(CodeStyleStore::TRANSFER_BYTES)) == 7);
    CHECK(take(styles.styleAt(LOGICAL_BYTES - 1)) == 7);
    CHECK(take(styles.styleAt(LOGICAL_BYTES)) == 0);
    CHECK(disk->usedBytes() == PHYSICAL_BYTES);
  }

  CHECK(disk->usedBytes() == 0);
  CHECK(budget->usage().bytes == baseline.bytes);
  CHECK(budget->usage().pages == baseline.pages);
}

TEST_CASE("uniform partial-page reload zeroes unwritten tail and dense restyles reuse payload") {
  constexpr auto PAGE = CodeStyleStore::TRANSFER_BYTES;
  constexpr auto PHYSICAL_BYTES = 2 * CodeStyleStore::DESCRIPTOR_BYTES + PAGE;
  auto budget = makeSourceBudget();
  auto disk = makeDiskBudget(PHYSICAL_BYTES);
  auto styles = take(CodeStyleStore::create(budget, disk));

  REQUIRE(styles.set(0, 11, 7));
  REQUIRE(styles.flush());
  CHECK(disk->usedBytes() == CodeStyleStore::DESCRIPTOR_BYTES);
  REQUIRE(styles.set(PAGE, 1, 9));
  REQUIRE(styles.flush());
  CHECK(styles.size() == PAGE + 1);
  CHECK(disk->usedBytes() == 2 * CodeStyleStore::DESCRIPTOR_BYTES);

  std::array<std::byte, 8> tail{};

  REQUIRE(styles.read(8, tail));

  const std::array expectedTail{std::byte{7}, std::byte{7}, std::byte{7}, std::byte{0},
                                std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0}};

  CHECK(tail == expectedTail);
  REQUIRE(styles.set(15, 2, 7));
  REQUIRE(styles.flush());
  CHECK(disk->usedBytes() == PHYSICAL_BYTES);
  CHECK(take(styles.styleAt(10)) == 7);
  CHECK(take(styles.styleAt(11)) == 0);
  CHECK(take(styles.styleAt(14)) == 0);
  CHECK(take(styles.styleAt(15)) == 7);
  CHECK(take(styles.styleAt(16)) == 7);
  CHECK(take(styles.styleAt(17)) == 0);

  std::array<std::byte, PAGE> dense;

  for (std::size_t index = 0; index < dense.size(); ++index) {
    dense[index] = static_cast<std::byte>(index % 2);
  }

  for (unsigned attempt = 0; attempt < 4; ++attempt) {
    REQUIRE(styles.set(0, PAGE, 5));
    REQUIRE(styles.flush());
    CHECK(disk->usedBytes() == PHYSICAL_BYTES);
    CHECK(take(styles.styleAt(PAGE)) == 9);
    REQUIRE(styles.write(0, dense));
    REQUIRE(styles.flush());
    CHECK(disk->usedBytes() == PHYSICAL_BYTES);
    CHECK(take(styles.styleAt(0)) == 0);
    CHECK(take(styles.styleAt(1)) == 1);
    CHECK(take(styles.styleAt(PAGE - 1)) == 1);
  }
}

TEST_CASE("logical gap above 4GiB stores real bounded metadata and only its nonuniform payload") {
  constexpr std::uint64_t DISTANT_OFFSET = 4ULL * 1024 * 1024 * 1024 + 17;
  constexpr auto DESCRIPTORS = (DISTANT_OFFSET / CodeStyleStore::TRANSFER_BYTES + 1) * CodeStyleStore::DESCRIPTOR_BYTES;
  constexpr auto PHYSICAL_BYTES = DESCRIPTORS + CodeStyleStore::TRANSFER_BYTES;
  auto budget = makeSourceBudget();
  auto disk = makeDiskBudget(PHYSICAL_BYTES);
  const auto baseline = budget->usage();

  {
    auto styles = take(CodeStyleStore::create(budget, disk));
    const auto admitted = budget->usage();

    REQUIRE(styles.set(DISTANT_OFFSET, 1, 123));
    REQUIRE(styles.flush());
    CHECK(styles.size() == DISTANT_OFFSET + 1);
    CHECK(disk->usedBytes() == PHYSICAL_BYTES);
    CHECK(budget->usage().bytes == admitted.bytes);
    CHECK(budget->usage().pages == admitted.pages);
    CHECK(take(styles.styleAt(0)) == 0);
    CHECK(take(styles.styleAt(DISTANT_OFFSET - 1)) == 0);
    CHECK(take(styles.styleAt(DISTANT_OFFSET)) == 123);
    CHECK(take(styles.styleAt(DISTANT_OFFSET + 1)) == 0);

    std::array<std::byte, 4> tail{};

    REQUIRE(styles.read(DISTANT_OFFSET - 2, tail));

    const std::array expected{std::byte{0}, std::byte{0}, std::byte{123}, std::byte{0}};

    CHECK(tail == expected);
  }

  CHECK(disk->usedBytes() == 0);
  CHECK(budget->usage().bytes == baseline.bytes);
  CHECK(budget->usage().pages == baseline.pages);
}

TEST_CASE("impossible physical descriptor or dense minimum has a permanent quota result") {
  auto budget = makeSourceBudget();

  SUBCASE("one descriptor cannot fit") {
    auto disk = makeDiskBudget(CodeStyleStore::DESCRIPTOR_BYTES - 1);
    auto styles = take(CodeStyleStore::create(budget, disk));

    CHECK(styles.set(0, 1, 7).error() == SourceError::PAGE_TOO_LARGE);
    CHECK(styles.size() == 0);
    CHECK(disk->usedBytes() == 0);
  }

  SUBCASE("own dense page plus its descriptor cannot fit") {
    auto disk = makeDiskBudget(CodeStyleStore::TRANSFER_BYTES + CodeStyleStore::DESCRIPTOR_BYTES - 1);
    auto styles = take(CodeStyleStore::create(budget, disk));
    std::array<std::byte, CodeStyleStore::TRANSFER_BYTES> dense;

    for (std::size_t index = 0; index < dense.size(); ++index) {
      dense[index] = static_cast<std::byte>(index % 2);
    }

    REQUIRE(styles.write(0, dense));
    CHECK(styles.flush().error() == SourceError::PAGE_TOO_LARGE);
    CHECK(styles.size() == dense.size());
    CHECK(disk->usedBytes() == CodeStyleStore::DESCRIPTOR_BYTES);
  }
}
