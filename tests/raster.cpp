// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>
#include <portals/raster.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <barrier>
#include <cstdlib>
#include <limits>
#include <new>
#include <thread>
#include <type_traits>
#include <vector>

namespace allocation_test {
thread_local bool fail{};
thread_local std::ptrdiff_t remaining{-1};
} // namespace allocation_test

void *operator new(std::size_t size) {
  if (allocation_test::fail || allocation_test::remaining == 0) {
    throw std::bad_alloc();
  }

  if (allocation_test::remaining > 0) {
    --allocation_test::remaining;
  }

  if (auto *result = std::malloc(size ? size : 1)) {
    return result;
  }

  throw std::bad_alloc();
}

void operator delete(void *value) noexcept {
  std::free(value);
}

void operator delete(void *value, std::size_t) noexcept {
  std::free(value);
}

void *operator new[](std::size_t size) {
  return ::operator new(size);
}

void operator delete[](void *value) noexcept {
  ::operator delete(value);
}

void operator delete[](void *value, std::size_t) noexcept {
  ::operator delete(value);
}

namespace {
using namespace portals;

template <class T> T take(std::expected<T, RasterError> result) {
  REQUIRE(result);

  return std::move(*result);
}

static_assert(!std::is_copy_constructible_v<RasterContext>);
static_assert(!std::is_copy_constructible_v<WritableRaster>);
static_assert(std::is_copy_constructible_v<RasterImage>);
static_assert(std::is_same_v<decltype(std::declval<const RasterImage &>().pixels()), std::span<const std::uint8_t>>);

TEST_CASE("RGB copy accepts a short final row and discards padding and tail") {
  auto context = take(RasterContext::create());
  std::array<std::uint8_t, 11> input{1, 2, 3, 99, 98, 4, 5, 6, 77, 76, 75};
  auto image = take(context.copyRgb({{1, 2}, 5, std::span(input).first(8)}));
  const std::array<std::uint8_t, 6> expected{1, 2, 3, 4, 5, 6};

  CHECK(std::ranges::equal(image.pixels(), expected));
  CHECK(image.extent() == RasterExtent{1, 2});
  CHECK(image.stride() == 3);

  auto tailed = take(context.copyRgb({{1, 2}, 5, input}));

  input.fill(0);
  CHECK(std::ranges::equal(image.pixels(), expected));
  CHECK(std::ranges::equal(tailed.pixels(), expected));
  CHECK(image.id() != tailed.id());
}

TEST_CASE("RGB geometry is checked before allocation or copying") {
  auto context = take(RasterContext::create());
  std::array<std::uint8_t, 6> input{};

  CHECK(context.makeBuffer({0, 1}).error().kind == RasterErrorKind::INVALID_GEOMETRY);
  CHECK(context.makeBuffer({1, -1}).error().kind == RasterErrorKind::INVALID_GEOMETRY);
  CHECK(context.copyRgb({{2, 1}, 5, input}).error().kind == RasterErrorKind::INVALID_GEOMETRY);
  CHECK(context.copyRgb({{1, 2}, 4, input}).error().kind == RasterErrorKind::INVALID_ARGUMENT);
  CHECK(context.copyRgb({{1, 3}, std::numeric_limits<std::size_t>::max(), input}).error().kind ==
        RasterErrorKind::INVALID_GEOMETRY);
  CHECK(context.copyRgb({{1, 2}, std::numeric_limits<std::size_t>::max(), input}).error().kind ==
        RasterErrorKind::INVALID_GEOMETRY);
  CHECK(context.makeBuffer({std::numeric_limits<std::int32_t>::max(), std::numeric_limits<std::int32_t>::max()})
          .error()
          .kind == RasterErrorKind::RESOURCE_LIMIT);
  CHECK(context.usage().resident_bytes == 0);
  CHECK(context.usage().resources == 0);
}

TEST_CASE("writable storage starts defined and seal transfers its allocation") {
  auto context = take(RasterContext::create());
  auto buffer = take(context.makeBuffer({2, 2}));

  CHECK(buffer.valid());
  CHECK(buffer.stride() == 6);
  CHECK(std::ranges::all_of(buffer.pixels(), [](auto byte) {
    return byte == 0;
  }));

  buffer.pixels()[4] = 42;
  const auto *allocation = buffer.pixels().data();
  auto moved = std::move(buffer);

  CHECK_FALSE(buffer.valid());
  CHECK(buffer.pixels().empty());

  auto image = take(std::move(moved).seal());

  CHECK_FALSE(moved.valid());
  CHECK(moved.pixels().empty());
  CHECK(image.pixels().data() == allocation);
  CHECK(image.pixels()[4] == 42);
  CHECK(context.usage().resources == 1);
  CHECK(context.usage().resident_bytes == 12);
  CHECK(std::move(moved).seal().error().kind == RasterErrorKind::INVALID_ARGUMENT);
}

TEST_CASE("seal refusal preserves caller storage after close") {
  auto context = take(RasterContext::create());
  auto buffer = take(context.makeBuffer({1, 1}));
  auto *allocation = buffer.pixels().data();

  buffer.pixels()[0] = 33;
  context.close();
  context.close();

  auto result = std::move(buffer).seal();

  REQUIRE_FALSE(result);
  CHECK(result.error().kind == RasterErrorKind::CLOSED);
  CHECK(buffer.pixels().data() == allocation);
  CHECK(buffer.pixels()[0] == 33);
  CHECK(context.makeBuffer({1, 1}).error().kind == RasterErrorKind::CLOSED);
}

TEST_CASE("a shared image holds one charge until its last alias dies") {
  RasterOptions options;

  options.max_resident_bytes = 6;

  auto context = take(RasterContext::create(options));
  const auto base_metadata = context.usage().metadata_bytes;
  auto image = take(std::move(take(context.makeBuffer({2, 1}))).seal());
  auto alias = image;
  const auto charged_metadata = context.usage().metadata_bytes;

  CHECK(charged_metadata > base_metadata);
  image = {};
  CHECK(context.usage().resident_bytes == 6);
  CHECK(context.usage().metadata_bytes == charged_metadata);
  CHECK(context.makeBuffer({1, 1}).error().kind == RasterErrorKind::RESOURCE_LIMIT);
  alias = {};
  CHECK(context.usage().resident_bytes == 0);
  CHECK(context.usage().metadata_bytes == base_metadata);
  CHECK(context.makeBuffer({2, 1}).has_value());
}

TEST_CASE("images survive context destruction and domains never alias identities") {
  RasterImage survivor;
  RasterResourceId retired_id;

  {
    auto context = take(RasterContext::create());
    auto buffer = take(context.makeBuffer({1, 1}));

    buffer.pixels()[2] = 71;
    survivor = take(std::move(buffer).seal());
    retired_id = survivor.id();
    CHECK(retired_id.domain == context.domainId());
  }

  auto context = take(RasterContext::create());
  auto other = take(context.copyRgb({{1, 1}, 3, survivor.pixels()}));

  CHECK(survivor.valid());
  CHECK(survivor.pixels()[2] == 71);
  CHECK(retired_id.domain != other.id().domain);
  CHECK(retired_id != other.id());
}

TEST_CASE("moving context closes the previous owned domain") {
  auto first = take(RasterContext::create());
  auto second = take(RasterContext::create());
  auto old_buffer = take(first.makeBuffer({1, 1}));
  const auto second_domain = second.domainId();

  first = std::move(second);

  CHECK(first.domainId() == second_domain);
  CHECK(second.domainId() == 0);
  CHECK(second.makeBuffer({1, 1}).error().kind == RasterErrorKind::CLOSED);
  CHECK(std::move(old_buffer).seal().error().kind == RasterErrorKind::CLOSED);
}

TEST_CASE("pixel resource resident metadata and work caps are independently enforced") {
  RasterOptions options;

  options.max_pixels = 1;

  auto pixels = take(RasterContext::create(options));

  CHECK(pixels.makeBuffer({2, 1}).error().kind == RasterErrorKind::RESOURCE_LIMIT);
  options = {};
  options.max_resource_bytes = 5;

  auto resource = take(RasterContext::create(options));

  CHECK(resource.makeBuffer({2, 1}).error().kind == RasterErrorKind::RESOURCE_LIMIT);
  options = {};
  options.max_copy_work = 5;

  auto work = take(RasterContext::create(options));
  const std::array<std::uint8_t, 6> source{};

  CHECK(work.makeBuffer({2, 1}).error().kind == RasterErrorKind::WORK_LIMIT);
  CHECK(work.copyRgb({{2, 1}, 6, source}).error().kind == RasterErrorKind::WORK_LIMIT);
  CHECK(work.usage().resources == 0);

  auto probe = take(RasterContext::create());
  const auto base_metadata = probe.usage().metadata_bytes;
  auto buffer = take(probe.makeBuffer({1, 1}));
  const auto full_metadata = probe.usage().metadata_bytes;

  options = {};
  options.max_metadata_bytes = full_metadata - 1;

  auto metadata = take(RasterContext::create(options));

  CHECK(metadata.makeBuffer({1, 1}).error().kind == RasterErrorKind::RESOURCE_LIMIT);
  CHECK(metadata.usage().metadata_bytes == base_metadata);
  options.max_metadata_bytes = base_metadata - 1;
  CHECK(RasterContext::create(options).error().kind == RasterErrorKind::RESOURCE_LIMIT);
  options = {};
  options.max_pixels = 0;
  CHECK(RasterContext::create(options).error().kind == RasterErrorKind::INVALID_ARGUMENT);
}

TEST_CASE("allocation errors leave reservations unchanged and preserve writable seal") {
  auto context = take(RasterContext::create());
  const auto base_metadata = context.usage().metadata_bytes;

  allocation_test::fail = true;
  auto creation = RasterContext::create();
  auto allocation = context.makeBuffer({1, 1});
  allocation_test::fail = false;

  CHECK_FALSE(creation);
  CHECK(creation.error().kind == RasterErrorKind::ALLOCATION_FAILURE);
  CHECK_FALSE(allocation);
  CHECK(allocation.error().kind == RasterErrorKind::ALLOCATION_FAILURE);
  CHECK(context.usage().metadata_bytes == base_metadata);
  CHECK(context.usage().resident_bytes == 0);

  allocation_test::remaining = 1;
  auto metadata_allocation = context.makeBuffer({1, 1});
  allocation_test::remaining = -1;

  REQUIRE_FALSE(metadata_allocation);
  CHECK(metadata_allocation.error().kind == RasterErrorKind::ALLOCATION_FAILURE);
  CHECK(context.usage().metadata_bytes == base_metadata);
  CHECK(context.usage().resident_bytes == 0);

  auto buffer = take(context.makeBuffer({1, 1}));

  allocation_test::fail = true;
  auto sealed = std::move(buffer).seal();
  allocation_test::fail = false;

  REQUIRE(sealed);
  CHECK_FALSE(buffer.valid());
}

TEST_CASE("limits reject admission before any allocation is attempted") {
  RasterOptions options;

  options.max_resident_bytes = 3;

  auto context = take(RasterContext::create(options));
  auto buffer = take(context.makeBuffer({1, 1}));

  allocation_test::fail = true;
  auto result = context.makeBuffer({1, 1});
  allocation_test::fail = false;

  REQUIRE_FALSE(result);
  CHECK(result.error().kind == RasterErrorKind::RESOURCE_LIMIT);
  CHECK(context.usage().resident_bytes == 3);
}

TEST_CASE("released and failed resource identities are never reused") {
  auto context = take(RasterContext::create());
  auto image = take(std::move(take(context.makeBuffer({1, 1}))).seal());
  const auto previous = image.id();

  image = {};
  allocation_test::fail = true;
  auto rejected = context.makeBuffer({1, 1});
  allocation_test::fail = false;

  REQUIRE_FALSE(rejected);
  CHECK(rejected.error().id.domain == previous.domain);
  CHECK(rejected.error().id.value > previous.value);

  auto next = take(std::move(take(context.makeBuffer({1, 1}))).seal());

  CHECK(next.id().domain == previous.domain);
  CHECK(next.id().value > rejected.error().id.value);
}

TEST_CASE("concurrent resource admission never overbooks the domain") {
  constexpr std::size_t WORKERS = 8;
  RasterOptions options;

  options.max_resident_bytes = 3;

  auto context = take(RasterContext::create(options));
  std::barrier rendezvous(static_cast<std::ptrdiff_t>(WORKERS));
  std::atomic<unsigned> accepted{};
  std::atomic<unsigned> rejected{};
  std::vector<std::jthread> workers;

  for (std::size_t index = 0; index < WORKERS; ++index) {
    workers.emplace_back([&] {
      rendezvous.arrive_and_wait();

      auto buffer = context.makeBuffer({1, 1});

      if (buffer) {
        ++accepted;
      } else if (buffer.error().kind == RasterErrorKind::RESOURCE_LIMIT) {
        ++rejected;
      }

      rendezvous.arrive_and_wait();
    });
  }

  workers.clear();
  CHECK(accepted == 1);
  CHECK(rejected == WORKERS - 1);
  CHECK(context.usage().resident_bytes == 0);
  CHECK(context.usage().resources == 0);
}

TEST_CASE("concurrent releases and admission preserve all resource charges") {
  constexpr std::size_t WORKERS = 8;
  constexpr std::size_t ITERATIONS = 32;
  RasterOptions options;

  options.max_resident_bytes = WORKERS * 3;

  auto context = take(RasterContext::create(options));
  const auto base_metadata = context.usage().metadata_bytes;
  std::atomic<unsigned> failures{};
  std::vector<std::jthread> workers;

  for (std::size_t index = 0; index < WORKERS; ++index) {
    workers.emplace_back([&] {
      for (std::size_t iteration = 0; iteration < ITERATIONS; ++iteration) {
        auto buffer = context.makeBuffer({1, 1});

        if (!buffer) {
          ++failures;

          continue;
        }

        auto image = std::move(*buffer).seal();

        if (!image || context.usage().resident_bytes > options.max_resident_bytes) {
          ++failures;
        }
      }
    });
  }

  workers.clear();
  CHECK(failures == 0);
  CHECK(context.usage().resident_bytes == 0);
  CHECK(context.usage().metadata_bytes == base_metadata);
  CHECK(context.usage().resources == 0);
}

TEST_CASE("close rejects concurrent seals while preserving each writable owner") {
  constexpr std::size_t WORKERS = 8;
  auto context = take(RasterContext::create());
  const auto base_metadata = context.usage().metadata_bytes;
  std::barrier rendezvous(static_cast<std::ptrdiff_t>(WORKERS + 1));
  std::atomic<unsigned> failures{};
  std::vector<std::jthread> workers;

  for (std::size_t index = 0; index < WORKERS; ++index) {
    workers.emplace_back([&, buffer = take(context.makeBuffer({1, 1}))]() mutable {
      auto *allocation = buffer.pixels().data();

      rendezvous.arrive_and_wait();
      rendezvous.arrive_and_wait();

      auto sealed = std::move(buffer).seal();

      if (sealed || sealed.error().kind != RasterErrorKind::CLOSED || buffer.pixels().data() != allocation) {
        ++failures;
      }
    });
  }

  rendezvous.arrive_and_wait();
  context.close();
  rendezvous.arrive_and_wait();
  workers.clear();
  CHECK(failures == 0);
  CHECK(context.usage().resident_bytes == 0);
  CHECK(context.usage().metadata_bytes == base_metadata);
  CHECK(context.makeBuffer({1, 1}).error().kind == RasterErrorKind::CLOSED);
}

TEST_CASE("seal and close linearize concurrent ownership transfer") {
  constexpr unsigned RACE_ATTEMPTS = 32;

  for (unsigned attempt = 0; attempt < RACE_ATTEMPTS; ++attempt) {
    auto context = take(RasterContext::create());
    auto buffer = take(context.makeBuffer({1, 1}));
    auto *allocation = buffer.pixels().data();
    std::expected<RasterImage, RasterError> result = std::unexpected(RasterError{});
    std::barrier rendezvous(2);

    buffer.pixels()[0] = 91;

    std::jthread sealer([&] {
      rendezvous.arrive_and_wait();
      result = std::move(buffer).seal();
    });
    std::jthread closer([&] {
      rendezvous.arrive_and_wait();
      context.close();
    });

    sealer.join();
    closer.join();

    if (result) {
      CHECK_FALSE(buffer.valid());
      CHECK(result->pixels().data() == allocation);
      CHECK(result->pixels()[0] == 91);
    } else {
      CHECK(result.error().kind == RasterErrorKind::CLOSED);
      CHECK(buffer.valid());
      CHECK(buffer.pixels().data() == allocation);
      CHECK(buffer.pixels()[0] == 91);
    }

    CHECK(context.usage().resident_bytes == 3);
    CHECK(context.usage().resources == 1);
    CHECK(context.makeBuffer({1, 1}).error().kind == RasterErrorKind::CLOSED);
    result = RasterImage{};
    buffer = {};
    CHECK(context.usage().resident_bytes == 0);
    CHECK(context.usage().resources == 0);
  }
}
} // namespace
