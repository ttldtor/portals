// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "../src/text/code_scratch_store.hpp"
#include "../src/text/code_scratch_store_test_access.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <doctest.h>
#include <expected>
#include <limits>
#include <memory>
#include <span>
#include <utility>

namespace {
using portals::SourceBudget;
using portals::SourceBudgetOptions;
using portals::SourceError;
using portals::detail::CodeScratchBudget;
using portals::detail::CodeScratchOptions;
using portals::detail::CodeScratchStore;
using portals::detail::CodeScratchTestAccess;
using portals::detail::CodeScratchTestHooks;

template <class T> T take(std::expected<T, SourceError> value) {
  REQUIRE(value);
  return std::move(*value);
}

std::shared_ptr<SourceBudget> makeSourceBudget() {
  return take(SourceBudget::create(SourceBudgetOptions{.maxBytes = 256 * 1024}));
}

std::shared_ptr<CodeScratchBudget> makeDiskBudget(std::uint64_t maxBytes) {
  return take(CodeScratchBudget::create(maxBytes));
}

std::byte byteValue(std::uint8_t value) noexcept {
  return static_cast<std::byte>(value);
}

std::uint8_t valueOf(std::byte value) noexcept {
  return std::to_integer<std::uint8_t>(value);
}

template <std::size_t N> void fillPattern(std::array<std::byte, N> &buffer, std::uint8_t seed) noexcept {
  for (std::size_t index = 0; index < buffer.size(); ++index) {
    buffer[index] = byteValue(static_cast<std::uint8_t>(seed + index));
  }
}

template <std::size_t N>
void expectBytes(const std::array<std::byte, N> &actual, const std::array<std::byte, N> &expected) {
  for (std::size_t index = 0; index < actual.size(); ++index) {
    CHECK(valueOf(actual[index]) == valueOf(expected[index]));
  }
}
} // namespace

TEST_CASE("cross-page append overwrite eviction and flush preserve bytes") {
  constexpr std::size_t TEST_PAGE_BYTES = 16;
  constexpr std::uint64_t TEST_DISK_QUOTA = 256;
  auto sourceBudget = makeSourceBudget();
  auto diskBudget = makeDiskBudget(TEST_DISK_QUOTA);
  const auto baseline = sourceBudget->usage();

  {
    auto store = take(CodeScratchStore::create(sourceBudget, diskBudget, {.pageBytes = TEST_PAGE_BYTES}));
    CHECK(store.size() == 0);
    CHECK(sourceBudget->usage().bytes == baseline.bytes + CodeScratchStore::FIXED_CREDIT_BYTES + TEST_PAGE_BYTES);
    CHECK(sourceBudget->usage().pages == baseline.pages + 1);
    CHECK(diskBudget->usedBytes() == 0);

    std::array<std::byte, 20> first{};
    fillPattern(first, 1);
    CHECK(store.write(0, std::span<const std::byte>(first.data(), first.size())).has_value());
    CHECK(store.size() == 20);
    CHECK(diskBudget->usedBytes() == 20);

    std::array<std::byte, 20> second{};
    fillPattern(second, 101);
    CHECK(store.write(20, std::span<const std::byte>(second.data(), second.size())).has_value());
    CHECK(store.size() == 40);
    CHECK(diskBudget->usedBytes() == 40);

    std::array<std::byte, 14> patch{};
    fillPattern(patch, 201);
    CHECK(store.write(7, std::span<const std::byte>(patch.data(), patch.size())).has_value());
    CHECK(store.size() == 40);
    CHECK(diskBudget->usedBytes() == 40);
    CHECK(store.flush().has_value());

    std::array<std::byte, 8> tail{};
    fillPattern(tail, 51);
    CHECK(store.write(40, std::span<const std::byte>(tail.data(), tail.size())).has_value());
    CHECK(store.size() == 48);
    CHECK(diskBudget->usedBytes() == 48);

    std::array<std::byte, 48> expected{};
    for (std::size_t index = 0; index < first.size(); ++index) {
      expected[index] = first[index];
    }
    for (std::size_t index = 0; index < second.size(); ++index) {
      expected[20 + index] = second[index];
    }
    for (std::size_t index = 0; index < patch.size(); ++index) {
      expected[7 + index] = patch[index];
    }
    for (std::size_t index = 0; index < tail.size(); ++index) {
      expected[40 + index] = tail[index];
    }

    std::array<std::byte, 48> actual{};
    for (std::size_t offset = 0; offset < expected.size(); offset += 8) {
      std::array<std::byte, 8> chunk{};
      const auto count = std::min<std::size_t>(chunk.size(), expected.size() - offset);
      CHECK(store.read(offset, std::span<std::byte>(chunk.data(), count)).has_value());
      for (std::size_t index = 0; index < count; ++index) {
        actual[offset + index] = chunk[index];
      }
    }
    expectBytes(actual, expected);

    std::array<std::byte, 16> finalTail{};
    fillPattern(finalTail, 221);
    CHECK(store.write(48, std::span<const std::byte>(finalTail.data(), finalTail.size())).has_value());
    CHECK(store.size() == 64);
    CHECK(diskBudget->usedBytes() == 64);

    std::array<std::byte, 16> readTail{};
    CHECK(store.read(48, std::span<std::byte>(readTail.data(), readTail.size())).has_value());
    expectBytes(readTail, finalTail);
    CHECK(store.flush().has_value());
    CHECK(diskBudget->usedBytes() == 64);
  }

  CHECK(sourceBudget->usage().bytes == baseline.bytes);
  CHECK(sourceBudget->usage().pages == baseline.pages);
  CHECK(sourceBudget->usage().work == baseline.work);
  CHECK(diskBudget->usedBytes() == 0);
}

TEST_CASE("quota gap and overflow failures do not extend visible size") {
  constexpr std::size_t TEST_PAGE_BYTES = 16;
  constexpr std::uint64_t TEST_DISK_QUOTA = 32;
  auto sourceBudget = makeSourceBudget();
  auto diskBudget = makeDiskBudget(TEST_DISK_QUOTA);
  const auto baseline = sourceBudget->usage();

  {
    auto store = take(CodeScratchStore::create(sourceBudget, diskBudget, {.pageBytes = TEST_PAGE_BYTES}));
    std::array<std::byte, 16> initial{};
    fillPattern(initial, 11);
    CHECK(store.write(0, std::span<const std::byte>(initial.data(), initial.size())).has_value());
    CHECK(store.size() == 16);
    CHECK(diskBudget->usedBytes() == 16);

    std::array<std::byte, 1> one{byteValue(7)};
    CHECK(store.write(17, std::span<const std::byte>(one.data(), one.size())).error() == SourceError::INVALID_ARGUMENT);
    CHECK(store.size() == 16);
    CHECK(diskBudget->usedBytes() == 16);

    CHECK(store.read(17, std::span<std::byte>()).error() == SourceError::INVALID_ARGUMENT);
    CHECK(store.read(16, std::span<std::byte>(one.data(), one.size())).error() == SourceError::INVALID_ARGUMENT);
    CHECK(store.read(16, std::span<std::byte>()).has_value());

    std::array<std::byte, 17> seventeen{};
    fillPattern(seventeen, 31);
    const auto beyondStoreQuota = store.write(16, std::span<const std::byte>(seventeen.data(), seventeen.size()));
    CHECK(!beyondStoreQuota.has_value());
    CHECK(beyondStoreQuota.error() == SourceError::PAGE_TOO_LARGE);
    CHECK(store.size() == 16);
    CHECK(diskBudget->usedBytes() == 16);

    std::array<std::byte, 33> thirtyThree{};
    fillPattern(thirtyThree, 61);
    const auto oversized = store.write(16, std::span<const std::byte>(thirtyThree.data(), thirtyThree.size()));
    CHECK(!oversized.has_value());
    CHECK(oversized.error() == SourceError::PAGE_TOO_LARGE);
    CHECK(store.size() == 16);
    CHECK(diskBudget->usedBytes() == 16);

    std::array<std::byte, 16> readBack{};
    CHECK(store.read(0, std::span<std::byte>(readBack.data(), readBack.size())).has_value());
    expectBytes(readBack, initial);

    CHECK(store.write(std::numeric_limits<std::uint64_t>::max() - 1, std::span<const std::byte>(one.data(), one.size()))
            .error() == SourceError::INVALID_ARGUMENT);
    CHECK(store.write(std::numeric_limits<std::uint64_t>::max(), std::span<const std::byte>(one.data(), one.size()))
            .error() == SourceError::INVALID_ARGUMENT);
    CHECK(store.read(std::numeric_limits<std::uint64_t>::max(), std::span<std::byte>()).error() ==
          SourceError::INVALID_ARGUMENT);
    CHECK(store.size() == 16);
    CHECK(diskBudget->usedBytes() == 16);
  }

  CHECK(sourceBudget->usage().bytes == baseline.bytes);
  CHECK(sourceBudget->usage().pages == baseline.pages);
  CHECK(diskBudget->usedBytes() == 0);
}

TEST_CASE("creation validates options and root credits") {
  auto tightBudget =
    take(SourceBudget::create(SourceBudgetOptions{.maxBytes = 4096 + CodeScratchStore::FIXED_CREDIT_BYTES}));
  auto diskBudget = makeDiskBudget(64);
  const auto baseline = tightBudget->usage();

  CHECK(CodeScratchStore::create(std::shared_ptr<SourceBudget>{}, diskBudget, {}).error() ==
        SourceError::INVALID_ARGUMENT);
  CHECK(CodeScratchStore::create(tightBudget, std::shared_ptr<CodeScratchBudget>{}, {}).error() ==
        SourceError::INVALID_ARGUMENT);
  CHECK(CodeScratchStore::create(tightBudget, diskBudget, {.pageBytes = 0}).error() == SourceError::INVALID_ARGUMENT);
  CHECK(
    CodeScratchStore::create(tightBudget, diskBudget, {.pageBytes = CodeScratchOptions::MAX_PAGE_BYTES + 1}).error() ==
    SourceError::INVALID_ARGUMENT);
  CHECK(CodeScratchStore::create(tightBudget, diskBudget, {.pageBytes = 16}).error() == SourceError::WOULD_BLOCK);
  CHECK(tightBudget->usage().bytes == baseline.bytes);
  CHECK(tightBudget->usage().pages == baseline.pages);
  CHECK(diskBudget->usedBytes() == 0);

  auto exactBudget =
    take(SourceBudget::create(SourceBudgetOptions{.maxBytes = 4096 + CodeScratchStore::FIXED_CREDIT_BYTES + 16}));
  const auto exactBaseline = exactBudget->usage();
  {
    auto store = take(CodeScratchStore::create(exactBudget, diskBudget, {.pageBytes = 16}));
    CHECK(exactBudget->usage().bytes == exactBaseline.bytes + CodeScratchStore::FIXED_CREDIT_BYTES + 16);
    CHECK(exactBudget->usage().pages == exactBaseline.pages + CodeScratchStore::CACHE_CREDIT_PAGES);
    CHECK(diskBudget->usedBytes() == 0);
  }
  CHECK(exactBudget->usage().bytes == exactBaseline.bytes);
  CHECK(exactBudget->usage().pages == exactBaseline.pages);
  CHECK(diskBudget->usedBytes() == 0);

  CHECK(CodeScratchOptions{}.pageBytes == CodeScratchOptions::DEFAULT_PAGE_BYTES);
  auto defaultBudget = makeSourceBudget();
  const auto defaultBaseline = defaultBudget->usage();
  {
    auto store = take(CodeScratchStore::create(defaultBudget, diskBudget));
    CHECK(defaultBudget->usage().bytes ==
          defaultBaseline.bytes + CodeScratchStore::FIXED_CREDIT_BYTES + CodeScratchOptions::DEFAULT_PAGE_BYTES);
  }
  CHECK(defaultBudget->usage().bytes == defaultBaseline.bytes);
  CHECK(defaultBudget->usage().pages == defaultBaseline.pages);
  CHECK(diskBudget->usedBytes() == 0);
}

TEST_CASE("shared disk quota and move lifetimes retain and release extents") {
  constexpr std::size_t TEST_PAGE_BYTES = 16;
  constexpr std::uint64_t TEST_DISK_QUOTA = 64;
  auto sourceBudget = makeSourceBudget();
  auto diskBudget = makeDiskBudget(TEST_DISK_QUOTA);
  const auto baseline = sourceBudget->usage();

  {
    auto first = take(CodeScratchStore::create(sourceBudget, diskBudget, {.pageBytes = TEST_PAGE_BYTES}));
    auto second = take(CodeScratchStore::create(sourceBudget, diskBudget, {.pageBytes = TEST_PAGE_BYTES}));
    CHECK(sourceBudget->usage().bytes == baseline.bytes + 2 * (CodeScratchStore::FIXED_CREDIT_BYTES + TEST_PAGE_BYTES));
    CHECK(sourceBudget->usage().pages == baseline.pages + 2 * CodeScratchStore::CACHE_CREDIT_PAGES);

    std::array<std::byte, 32> data{};
    fillPattern(data, 13);
    CHECK(first.write(0, std::span<const std::byte>(data.data(), data.size())).has_value());
    CHECK(second.write(0, std::span<const std::byte>(data.data(), data.size())).has_value());
    CHECK(diskBudget->usedBytes() == 64);

    std::array<std::byte, 1> one{byteValue(99)};
    CHECK(second.write(32, std::span<const std::byte>(one.data(), one.size())).error() == SourceError::WOULD_BLOCK);
    CHECK(first.write(32, std::span<const std::byte>(one.data(), one.size())).error() == SourceError::WOULD_BLOCK);
    CHECK(second.size() == 32);
    CHECK(first.size() == 32);

    std::array<std::byte, 65> oversized{};
    fillPattern(oversized, 41);
    CHECK(first.write(32, std::span<const std::byte>(oversized.data(), oversized.size())).error() ==
          SourceError::PAGE_TOO_LARGE);
    CHECK(first.size() == 32);
    CHECK(diskBudget->usedBytes() == 64);

    first = std::move(second);
    CHECK(first.size() == 32);
    CHECK(diskBudget->usedBytes() == 32);
    CHECK(sourceBudget->usage().bytes == baseline.bytes + CodeScratchStore::FIXED_CREDIT_BYTES + TEST_PAGE_BYTES);
    CHECK(sourceBudget->usage().pages == baseline.pages + 1);
    CHECK(second.size() == 0);
    CHECK(second.read(0, std::span<std::byte>()).error() == SourceError::CLOSED);
    CHECK(second.write(0, std::span<const std::byte>()).error() == SourceError::CLOSED);
    CHECK(second.flush().error() == SourceError::CLOSED);

    std::array<std::byte, 32> readBack{};
    CHECK(first.read(0, std::span<std::byte>(readBack.data(), readBack.size())).has_value());
    expectBytes(readBack, data);

    auto third = std::move(first);
    CHECK(first.size() == 0);
    CHECK(first.read(0, std::span<std::byte>()).error() == SourceError::CLOSED);
    CHECK(diskBudget->usedBytes() == 32);
    CHECK(third.size() == 32);

    CHECK(third.write(32, std::span<const std::byte>(data.data(), data.size())).has_value());
    CHECK(third.size() == 64);
    CHECK(diskBudget->usedBytes() == 64);
  }

  CHECK(sourceBudget->usage().bytes == baseline.bytes);
  CHECK(sourceBudget->usage().pages == baseline.pages);
  CHECK(sourceBudget->usage().work == baseline.work);
  CHECK(diskBudget->usedBytes() == 0);
}

TEST_CASE("UINT64 budget arithmetic and one byte offset caps") {
  constexpr std::uint64_t HALF = std::numeric_limits<std::uint64_t>::max() / 2;
  auto budget = makeDiskBudget(std::numeric_limits<std::uint64_t>::max());
  CHECK(budget->maxBytes() == std::numeric_limits<std::uint64_t>::max());
  auto empty = take(budget->reserve(0));
  CHECK(empty.bytes() == 0);
  CHECK(budget->usedBytes() == 0);

  {
    auto first = take(budget->reserve(HALF + 1));
    CHECK(first.bytes() == HALF + 1);
    CHECK(budget->usedBytes() == HALF + 1);
    auto second = take(budget->reserve(HALF));
    CHECK(second.bytes() == HALF);
    CHECK(budget->usedBytes() == std::numeric_limits<std::uint64_t>::max());
    const auto blocked = budget->reserve(1);
    CHECK(!blocked.has_value());
    CHECK(blocked.error() == SourceError::WOULD_BLOCK);
    const auto atLimit = budget->reserve(std::numeric_limits<std::uint64_t>::max());
    CHECK(!atLimit.has_value());
    CHECK(atLimit.error() == SourceError::WOULD_BLOCK);
  }
  CHECK(budget->usedBytes() == 0);
  auto smallBudget = makeDiskBudget(32);
  CHECK(smallBudget->reserve(33).error() == SourceError::PAGE_TOO_LARGE);
  CHECK(smallBudget->usedBytes() == 0);

  auto sourceBudget = makeSourceBudget();
  auto diskBudget = makeDiskBudget(32);
  const auto baseline = sourceBudget->usage();
  {
    auto store = take(CodeScratchStore::create(sourceBudget, diskBudget, {.pageBytes = 16}));
    std::array<std::byte, 1> one{byteValue(5)};
    CHECK(store.write(0, std::span<const std::byte>(one.data(), one.size())).has_value());
    CHECK(store.size() == 1);
    CHECK(store.write(std::numeric_limits<std::uint64_t>::max() - 1, std::span<const std::byte>(one.data(), one.size()))
            .error() == SourceError::INVALID_ARGUMENT);
    CHECK(store.write(std::numeric_limits<std::uint64_t>::max(), std::span<const std::byte>(one.data(), one.size()))
            .error() == SourceError::INVALID_ARGUMENT);
    CHECK(store.write(std::numeric_limits<std::uint32_t>::max(), std::span<const std::byte>(one.data(), one.size()))
            .error() == SourceError::INVALID_ARGUMENT);
    CHECK(store.read(std::numeric_limits<std::uint64_t>::max(), std::span<std::byte>()).error() ==
          SourceError::INVALID_ARGUMENT);
    CHECK(
      store.read(std::numeric_limits<std::uint64_t>::max() - 1, std::span<std::byte>(one.data(), one.size())).error() ==
      SourceError::INVALID_ARGUMENT);
    CHECK(store.size() == 1);
  }
  CHECK(sourceBudget->usage().bytes == baseline.bytes);
  CHECK(sourceBudget->usage().pages == baseline.pages);
  CHECK(diskBudget->usedBytes() == 0);
}

TEST_CASE("injected writeback failure poisons partial extension and retains credits") {
  constexpr std::size_t TEST_PAGE_BYTES = 16;
  constexpr std::uint64_t TEST_DISK_QUOTA = 128;
  auto sourceBudget = makeSourceBudget();
  auto diskBudget = makeDiskBudget(TEST_DISK_QUOTA);
  const auto baseline = sourceBudget->usage();
  CodeScratchTestHooks hooks;
  hooks.failAfterSuccessfulFlushes = 1;

  {
    auto store = take(CodeScratchStore::create(sourceBudget, diskBudget, {.pageBytes = TEST_PAGE_BYTES}));
    CodeScratchTestAccess::attach(store, hooks);
    std::array<std::byte, 16> initial{};
    fillPattern(initial, 21);
    CHECK(store.write(0, std::span<const std::byte>(initial.data(), initial.size())).has_value());
    CHECK(store.size() == 16);
    CHECK(diskBudget->usedBytes() == 16);

    std::array<std::byte, 32> extension{};
    fillPattern(extension, 101);
    const auto failed = store.write(16, std::span<const std::byte>(extension.data(), extension.size()));
    CHECK(!failed.has_value());
    CHECK(failed.error() == SourceError::IO_ERROR);
    CHECK(store.size() == 16);
    CHECK(diskBudget->usedBytes() == 48);
    CHECK(hooks.successfulFlushes == 1);
    CHECK(hooks.injectedFailures == 1);

    std::array<std::byte, 4> four{};
    CHECK(store.read(0, std::span<std::byte>(four.data(), four.size())).error() == SourceError::IO_ERROR);
    CHECK(store.read(16, std::span<std::byte>(four.data(), four.size())).error() == SourceError::IO_ERROR);
    CHECK(store.write(0, std::span<const std::byte>(four.data(), four.size())).error() == SourceError::IO_ERROR);
    CHECK(store.flush().error() == SourceError::IO_ERROR);
  }

  CHECK(sourceBudget->usage().bytes == baseline.bytes);
  CHECK(sourceBudget->usage().pages == baseline.pages);
  CHECK(sourceBudget->usage().work == baseline.work);
  CHECK(diskBudget->usedBytes() == 0);
}
