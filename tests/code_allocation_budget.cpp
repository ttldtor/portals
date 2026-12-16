// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "../src/text/code_allocation_budget.hpp"
#include <doctest.h>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {
using namespace portals;
using namespace portals::detail;

std::shared_ptr<SourceBudget> rootBudget() {
  auto root = SourceBudget::create();
  REQUIRE(root.has_value());
  return *root;
}

std::shared_ptr<CodeAllocationBudget> workspace(const std::shared_ptr<SourceBudget> &root,
                                                std::size_t capacity = 4096) {
  auto value = CodeAllocationBudget::create(root, capacity);
  REQUIRE(value.has_value());
  return *value;
}

void checkBaseline(const std::shared_ptr<SourceBudget> &root, const SourceBudgetUsage &baseline) {
  const auto current = root->usage();

  CHECK(current.bytes == baseline.bytes);
  CHECK(current.pages == baseline.pages);
  CHECK(current.work == baseline.work);
  CHECK(current.consumers == baseline.consumers);
}

using Text = std::basic_string<char, std::char_traits<char>, CodeAllocator<char>>;
constexpr std::size_t STRING_WORKSPACE_BYTES = 64 * 1024;
} // namespace

TEST_CASE("lexical heap workspace admits capacity before allocations and returns it after last allocator") {
  auto root = rootBudget();
  const auto baseline = root->usage().bytes;
  std::weak_ptr<CodeAllocationBudget> retired;
  std::optional<std::vector<int, CodeAllocator<int>>> retained;
  {
    auto budget = workspace(root);
    retired = budget;
    CHECK(root->usage().bytes == baseline + budget->capacity() + CodeAllocationBudget::METADATA_BYTES);
    {
      CodeAllocationScope scope(budget);
      retained.emplace();
      retained->assign(32, 7);
      CHECK(budget->usedBytes() >= 32 * sizeof(int));
      CHECK(budget->peakBytes() <= budget->capacity());
    }
    CHECK_FALSE(currentCodeAllocationBudget());
  }
  CHECK_FALSE(retired.expired());
  CHECK(root->usage().bytes > baseline);
  retained.reset();
  CHECK(retired.expired());
  CHECK(root->usage().bytes == baseline);
}

TEST_CASE("lexical heap limits fail before allocation and retain the first cause") {
  auto root = rootBudget();
  auto budget = workspace(root, 1024);
  auto first = budget->allocate(256, alignof(int));
  REQUIRE(first.has_value());
  const auto used = budget->usedBytes();
  auto rejected = budget->allocate(1024, alignof(int));
  CHECK_FALSE(rejected.has_value());
  CHECK(rejected.error() == SourceError::PAGE_TOO_LARGE);
  CHECK(budget->usedBytes() == used);
  budget->fail(SourceError::NO_MEMORY);
  CHECK(budget->failure() == SourceError::PAGE_TOO_LARGE);
  budget->deallocate(*first, 256, alignof(int));
  CHECK(budget->usedBytes() == 0);
  CHECK(budget->allocate(1, alignof(int)).error() == SourceError::PAGE_TOO_LARGE);
  CHECK(budget->peakBytes() == used);

  auto invalid = workspace(root);
  CHECK(invalid->allocate(1, 3).error() == SourceError::INVALID_ARGUMENT);
  CHECK(invalid->usedBytes() == 0);
  auto overflow = workspace(root);
  CHECK(overflow->allocate(std::numeric_limits<std::size_t>::max(), alignof(int)).error() ==
        SourceError::PAGE_TOO_LARGE);
  CHECK(overflow->usedBytes() == 0);
}

TEST_CASE("lexical allocator reuses released capacity and supports alignment and nested scopes") {
  auto root = rootBudget();
  auto outer = workspace(root);
  auto inner = workspace(root);
  CodeAllocationScope scope(outer);
  CHECK(currentCodeAllocationBudget() == outer);
  for (int repeat = 0; repeat != 10000; ++repeat) {
    std::vector<int, CodeAllocator<int>> values(128, repeat);
    CHECK(values.front() == repeat);
  }
  CHECK(outer->usedBytes() == 0);
  CHECK_FALSE(outer->failure());
  {
    CodeAllocationScope nested(inner);

    struct alignas(256) Aligned {
      int value;
    };

    CodeAllocator<Aligned> allocator;
    auto *storage = allocator.allocate(1);
    CHECK(reinterpret_cast<std::uintptr_t>(storage) % alignof(Aligned) == 0);
    CHECK(inner->usedBytes() > 0);
    CHECK(outer->usedBytes() == 0);
    allocator.deallocate(storage, 1);
    CHECK(inner->usedBytes() == 0);
  }
  CHECK(currentCodeAllocationBudget() == outer);
}

TEST_CASE("lexical allocator has no global fallback or cross-thread default budget") {
  CodeAllocator<int> missing;
  CHECK_THROWS_AS(missing.allocate(1), std::bad_alloc);
  auto root = rootBudget();
  auto budget = workspace(root);
  CodeAllocationScope scope(budget);
  bool isolated = false;
  std::thread worker([&] {
    isolated = !currentCodeAllocationBudget();
    CodeAllocationScope local(budget);
    CodeAllocator<int> allocator;
    auto *storage = allocator.allocate(8);
    allocator.deallocate(storage, 8);
  });
  worker.join();
  CHECK(isolated);
  CHECK(budget->usedBytes() == 0);
  CHECK(currentCodeAllocationBudget() == budget);
}

TEST_CASE("lexical workspace rejects impossible root demand and allocator multiplication overflow") {
  auto root = rootBudget();
  CHECK(CodeAllocationBudget::create({}, 1024).error() == SourceError::INVALID_ARGUMENT);
  CHECK(CodeAllocationBudget::create(root, 0).error() == SourceError::INVALID_ARGUMENT);
  CHECK(CodeAllocationBudget::create(root, std::numeric_limits<std::size_t>::max()).error() ==
        SourceError::PAGE_TOO_LARGE);
  CHECK(CodeAllocationBudget::create(root, root->options().maxBytes).error() == SourceError::PAGE_TOO_LARGE);
  auto budget = workspace(root);
  CodeAllocationScope scope(budget);
  CodeAllocator<std::uint64_t> allocator;
  constexpr auto TOO_MANY = std::numeric_limits<std::size_t>::max() / sizeof(std::uint64_t) + 1;
  CHECK_THROWS_AS(allocator.allocate(TOO_MANY), std::bad_array_new_length);
  CHECK(budget->failure() == SourceError::PAGE_TOO_LARGE);
  CHECK(budget->usedBytes() == 0);
}

TEST_CASE("rebound node allocator retains credit through retirement on another thread") {
  auto root = rootBudget();
  const auto baseline = root->usage().bytes;
  using Nodes = std::map<int, int, std::less<int>, CodeAllocator<std::pair<const int, int>>>;
  std::unique_ptr<Nodes> retained;
  std::weak_ptr<CodeAllocationBudget> retired;
  {
    auto budget = workspace(root);
    retired = budget;
    CodeAllocationScope scope(budget);
    retained = std::make_unique<Nodes>();
    for (int index = 0; index != 16; ++index)
      retained->emplace(index, index * index);
    CHECK(budget->usedBytes() > 0);
  }
  CHECK_FALSE(currentCodeAllocationBudget());
  CHECK_FALSE(retired.expired());
  CHECK(root->usage().bytes > baseline);
  bool isolated = false;
  std::thread worker([owner = std::move(retained), &isolated]() mutable {
    isolated = !currentCodeAllocationBudget();
    owner.reset();
  });
  worker.join();
  CHECK(isolated);
  CHECK(retired.expired());
  CHECK(root->usage().bytes == baseline);
}

TEST_CASE("same-type allocator move construction preserves both owners outside the lexical scope") {
  auto root = rootBudget();
  const auto baseline = root->usage();
  std::weak_ptr<CodeAllocationBudget> retired;
  std::optional<CodeAllocator<int>> source, destination;

  {
    auto budget = workspace(root);

    retired = budget;
    CodeAllocationScope scope(budget);

    source.emplace();
    destination.emplace(std::move(*source));
    REQUIRE(*source == *destination);
  }

  REQUIRE_FALSE(currentCodeAllocationBudget());
  REQUIRE_FALSE(retired.expired());
  auto *first = source->allocate(4);
  auto *second = destination->allocate(8);

  source->deallocate(first, 4);
  destination->deallocate(second, 8);
  CHECK(retired.lock()->usedBytes() == 0);
  CHECK_FALSE(retired.lock()->failure());
  source.reset();
  CHECK_FALSE(retired.expired());
  destination.reset();
  CHECK(retired.expired());
  checkBaseline(root, baseline);
}

TEST_CASE("allocator move assignment preserves the source and retires only replaced owners") {
  auto root = rootBudget();
  const auto baseline = root->usage();
  auto first = workspace(root);
  auto second = workspace(root);
  std::weak_ptr<CodeAllocationBudget> firstRetired = first, secondRetired = second;
  std::optional<CodeAllocator<int>> source, destination, previousDestination;

  {
    CodeAllocationScope scope(first);

    source.emplace();
  }

  {
    CodeAllocationScope scope(second);

    destination.emplace();
    previousDestination.emplace(*destination);
  }

  first.reset();
  second.reset();
  *destination = std::move(*source);
  REQUIRE(*source == *destination);
  REQUIRE(*previousDestination != *destination);
  auto *self = &*source;

  *source = std::move(*self);
  REQUIRE(*source == *destination);
  auto *one = source->allocate(4);
  auto *two = destination->allocate(8);
  auto *old = previousDestination->allocate(2);

  source->deallocate(one, 4);
  destination->deallocate(two, 8);
  previousDestination->deallocate(old, 2);
  CHECK(firstRetired.lock()->usedBytes() == 0);
  CHECK(secondRetired.lock()->usedBytes() == 0);
  CHECK_FALSE(firstRetired.lock()->failure());
  CHECK_FALSE(secondRetired.lock()->failure());
  previousDestination.reset();
  CHECK(secondRetired.expired());
  CHECK_FALSE(firstRetired.expired());
  source.reset();
  CHECK_FALSE(firstRetired.expired());
  destination.reset();
  CHECK(firstRetired.expired());
  checkBaseline(root, baseline);
}

TEST_CASE("short and heap string move construction returns every proxy and payload charge") {
  for (const auto length : {std::size_t{5}, std::size_t{256}}) {
    INFO("source length=", length);
    auto root = rootBudget();
    const auto baseline = root->usage();
    std::weak_ptr<CodeAllocationBudget> retired;
    std::optional<Text> source, destination;
    const std::string expected(length, 'x');

    {
      auto budget = workspace(root, STRING_WORKSPACE_BYTES);

      retired = budget;
      CodeAllocationScope scope(budget);

      source.emplace(expected.data(), expected.size());
      destination.emplace(std::move(*source));
      REQUIRE(source->get_allocator() == destination->get_allocator());
      CHECK(std::string_view(destination->data(), destination->size()) == expected);
    }

    REQUIRE_FALSE(currentCodeAllocationBudget());
    REQUIRE_FALSE(retired.expired());
    source->assign("reused source");
    destination->append(" appended");
    CHECK(std::string_view(source->data(), source->size()) == "reused source");
    auto inspection = retired.lock();

    source.reset();
    destination.reset();
    CHECK(inspection->usedBytes() == 0);
    CHECK_FALSE(inspection->failure());
    CHECK(root->usage().bytes > baseline.bytes);
    inspection.reset();
    CHECK(retired.expired());
    checkBaseline(root, baseline);
  }
}

TEST_CASE("string move assignment preserves residual proxies for equal and unequal budgets") {
  for (const bool equal : {true, false}) {
    for (const auto length : {std::size_t{5}, std::size_t{256}}) {
      INFO("equal budgets=", equal, ", source length=", length);
      auto root = rootBudget();
      const auto baseline = root->usage();
      auto first = workspace(root, STRING_WORKSPACE_BYTES);
      auto second = equal ? first : workspace(root, STRING_WORKSPACE_BYTES);
      std::weak_ptr<CodeAllocationBudget> firstRetired = first, secondRetired = second;
      std::optional<Text> source, destination;
      const std::string expected(length, 's');

      {
        CodeAllocationScope scope(first);

        source.emplace(expected.data(), expected.size());
      }

      {
        CodeAllocationScope scope(second);

        destination.emplace(length == 5 ? 256 : 5, 'd');
      }

      REQUIRE_FALSE(currentCodeAllocationBudget());
      *destination = std::move(*source);
      REQUIRE(source->get_allocator() == destination->get_allocator());
      CHECK(std::string_view(destination->data(), destination->size()) == expected);
      source->assign("reused");
      destination->append(" tail");
      source.reset();
      destination.reset();
      CHECK(first->usedBytes() == 0);
      CHECK(second->usedBytes() == 0);
      CHECK_FALSE(first->failure());
      CHECK_FALSE(second->failure());
      first.reset();
      second.reset();
      CHECK(firstRetired.expired());
      CHECK(secondRetired.expired());
      checkBaseline(root, baseline);
    }
  }
}

TEST_CASE("temporary string map keys and moved string members retire their lexical ownership") {
  struct Option {
    Text name;
    Text value;
  };

  using Entry = std::pair<const Text, Option>;
  using Options = std::map<Text, Option, std::less<>, CodeAllocator<Entry>>;
  auto root = rootBudget();
  const auto baseline = root->usage();
  auto budget = workspace(root, STRING_WORKSPACE_BYTES);
  std::optional<Options> options;

  {
    CodeAllocationScope scope(budget);

    options.emplace();
    (*options)[Text("short")] = Option{Text("name"), Text("value")};
    (*options)[Text(256, 'k')] = Option{Text(256, 'n'), Text(256, 'v')};
    CHECK(options->size() == 2);
    CHECK(budget->usedBytes() > 0);
  }

  CHECK_FALSE(currentCodeAllocationBudget());
  options.reset();
  CHECK(budget->usedBytes() == 0);
  CHECK_FALSE(budget->failure());
  budget.reset();
  checkBaseline(root, baseline);
}
