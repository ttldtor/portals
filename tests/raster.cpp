// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>
#include <portals/frame_stream.hpp>
#include <portals/raster.hpp>
#include <portals/raster_paint.hpp>
#include <portals/source_budget.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <barrier>
#include <cstdlib>
#include <limits>
#include <new>
#include <semaphore>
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

template <class T, class E> T take(std::expected<T, E> result) {
  REQUIRE(result);

  return std::move(*result);
}

std::shared_ptr<SourceBudget> sharedBudget(std::size_t bytes = 64 * 1024) {
  return take(SourceBudget::create({.maxBytes = bytes}));
}

class BudgetWake final : public detail::FrameStreamWake {
public:
  BudgetWake(std::shared_ptr<SourceBudget> root, const RasterContext &context, std::size_t &released_usage) noexcept
      : root_(std::move(root)), context_(context), released_usage_(released_usage) {
  }

  ~BudgetWake() override {
    // Host cleanup can inspect accounting without reentering a held domain lock.
    released_usage_ = root_->usage().bytes;
    (void)context_.usage();
  }

  bool reservePublication() noexcept override {
    return true;
  }

  void notify() noexcept override {
    if (block.exchange(false)) {
      entered.release();
      resume.acquire();
    }
  }

  std::size_t metadataBytes() const noexcept override {
    return sizeof(BudgetWake);
  }

  std::atomic<bool> block{};
  std::binary_semaphore entered{0};
  std::binary_semaphore resume{0};

private:
  std::shared_ptr<SourceBudget> root_;
  const RasterContext &context_;
  std::size_t &released_usage_;
};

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

TEST_CASE("shared raster roots reject exhaustion before domain or pixel allocation") {
  auto empty_root = sharedBudget(SourceBudget::ROOT_METADATA_BYTES);

  allocation_test::fail = true;
  auto rejected_domain = RasterContext::create({.budget = empty_root});
  allocation_test::fail = false;

  REQUIRE_FALSE(rejected_domain);
  CHECK(rejected_domain.error().kind == RasterErrorKind::RESOURCE_LIMIT);
  CHECK(empty_root->usage().bytes == SourceBudget::ROOT_METADATA_BYTES);

  auto root = sharedBudget();
  auto context = take(RasterContext::create({.budget = root}));
  const auto baseline = context.usage();
  auto text_credit = take(root->reserve({root->options().maxBytes - root->usage().bytes, 0, 0, 0}));

  allocation_test::fail = true;
  auto rejected_image = context.makeBuffer({1, 1});
  auto rejected_stream = context.makeFrameStream();
  allocation_test::fail = false;

  REQUIRE_FALSE(rejected_image);
  REQUIRE_FALSE(rejected_stream);
  CHECK(rejected_image.error().kind == RasterErrorKind::RESOURCE_LIMIT);
  CHECK(rejected_stream.error().kind == RasterErrorKind::RESOURCE_LIMIT);
  CHECK(context.usage().metadata_bytes == baseline.metadata_bytes);
  CHECK(context.usage().resources == 0);
  CHECK(root->usage().bytes == root->options().maxBytes);
}

TEST_CASE("full shared raster allocation remains charged through aliases and a tiny crop") {
  CHECK_FALSE(RasterImage{}.budget());

  auto plain = take(RasterContext::create());
  auto unbudgeted = take(std::move(take(plain.makeBuffer({1, 1}))).seal());

  CHECK_FALSE(unbudgeted.budget());

  auto root = sharedBudget();
  const auto root_only = root->usage().bytes;
  RasterCommand crop;
  RasterImage alias;
  std::size_t retained{};

  {
    auto context = take(RasterContext::create({.budget = root}));
    auto image = take(std::move(take(context.makeBuffer({16, 16}))).seal());

    crop.image = image;
    crop.source = {7, 7, 1, 1};
    alias = image;
    retained = root->usage().bytes;
    CHECK(retained - root_only >= image.pixels().size());
    context.close();
    image = {};
    CHECK(root->usage().bytes == retained);
  }

  CHECK(root->usage().bytes == retained);
  alias = {};
  CHECK(root->usage().bytes == retained);
  CHECK(crop.image.pixels().size() == 16 * 16 * 3);

  allocation_test::fail = true;
  auto actual_root = crop.image.budget();
  allocation_test::fail = false;

  CHECK(actual_root == root);
  crop = {};
  CHECK(root->usage().bytes == root_only);
}

TEST_CASE("local raster caps remain independent of an abundant shared root") {
  auto root = sharedBudget();
  RasterOptions options;

  options.budget = root;
  options.max_resident_bytes = 3;

  auto context = take(RasterContext::create(options));
  auto buffer = take(context.makeBuffer({1, 1}));
  const auto charged = root->usage().bytes;
  auto rejected = context.makeBuffer({1, 1});

  REQUIRE_FALSE(rejected);
  CHECK(rejected.error().kind == RasterErrorKind::RESOURCE_LIMIT);
  CHECK(root->usage().bytes == charged);
  CHECK(context.usage().resident_bytes == 3);
}

TEST_CASE("shared raster allocation and stream failures roll back both ledgers") {
  auto root = sharedBudget();
  const auto root_only = root->usage().bytes;

  allocation_test::fail = true;
  auto rejected_context = RasterContext::create({.budget = root});
  allocation_test::fail = false;

  REQUIRE_FALSE(rejected_context);
  CHECK(rejected_context.error().kind == RasterErrorKind::ALLOCATION_FAILURE);
  CHECK(root->usage().bytes == root_only);

  auto context = take(RasterContext::create({.budget = root}));
  const auto baseline = root->usage().bytes;
  const auto local_metadata = context.usage().metadata_bytes;

  for (std::ptrdiff_t admitted_allocations : {0, 1}) {
    allocation_test::remaining = admitted_allocations;
    auto rejected = context.makeBuffer({4, 4});
    allocation_test::remaining = -1;

    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().kind == RasterErrorKind::ALLOCATION_FAILURE);
    CHECK(root->usage().bytes == baseline);
    CHECK(context.usage().metadata_bytes == local_metadata);
    CHECK(context.usage().resident_bytes == 0);
    CHECK(context.usage().resources == 0);
  }

  allocation_test::fail = true;
  auto rejected_stream = context.makeFrameStream();
  allocation_test::fail = false;

  REQUIRE_FALSE(rejected_stream);
  CHECK(rejected_stream.error().kind == RasterErrorKind::ALLOCATION_FAILURE);
  CHECK(root->usage().bytes == baseline);
  CHECK(context.usage().metadata_bytes == local_metadata);

  auto writable = take(context.makeBuffer({4, 4}));
  const auto charged = root->usage().bytes;

  context.close();
  CHECK(std::move(writable).seal().error().kind == RasterErrorKind::CLOSED);
  CHECK(root->usage().bytes == charged);
  writable = {};
  CHECK(root->usage().bytes == baseline);
}

TEST_CASE("shared stream and prepaid attachment metadata release only after their final owners") {
  using Access = detail::FrameStreamAccess;
  auto root = sharedBudget();
  auto context = take(RasterContext::create({.budget = root}));
  const auto domain_bytes = root->usage().bytes;

  {
    auto stream = take(context.makeFrameStream());
    const auto stream_bytes = root->usage().bytes;

    CHECK(stream_bytes > domain_bytes);

    auto capacity = take(root->reserve({root->options().maxBytes - stream_bytes, 0, 0, 0}));

    allocation_test::fail = true;
    auto exhausted = Access::reserveAttachment(stream.consumer, context.domainId(), sizeof(BudgetWake));
    allocation_test::fail = false;

    REQUIRE_FALSE(exhausted);
    CHECK(exhausted.error().kind == RasterErrorKind::RESOURCE_LIMIT);
    capacity = {};
    CHECK(root->usage().bytes == stream_bytes);

    allocation_test::fail = true;
    auto failed_reservation = Access::reserveAttachment(stream.consumer, context.domainId(), sizeof(BudgetWake));
    allocation_test::fail = false;

    REQUIRE_FALSE(failed_reservation);
    CHECK(failed_reservation.error().kind == RasterErrorKind::ALLOCATION_FAILURE);
    CHECK(root->usage().bytes == stream_bytes);

    auto overflow =
      Access::reserveAttachment(stream.consumer, context.domainId(), std::numeric_limits<std::size_t>::max());

    REQUIRE_FALSE(overflow);
    CHECK(overflow.error().kind == RasterErrorKind::RESOURCE_LIMIT);
    CHECK(root->usage().bytes == stream_bytes);

    auto reservation = take(Access::reserveAttachment(stream.consumer, context.domainId(), sizeof(BudgetWake)));
    auto pin = reservation.metadataPin();
    const auto attached_bytes = root->usage().bytes;
    std::size_t during_cleanup{};
    auto wake = std::make_shared<BudgetWake>(root, context, during_cleanup);

    allocation_test::fail = true;
    auto failed_attach = Access::attach(stream.consumer, std::move(reservation), wake);
    allocation_test::fail = false;

    REQUIRE_FALSE(failed_attach);
    CHECK(failed_attach.error().kind == RasterErrorKind::ALLOCATION_FAILURE);
    CHECK(reservation.valid());
    CHECK(root->usage().bytes == attached_bytes);
    REQUIRE(Access::attach(stream.consumer, std::move(reservation), wake));
    Access::detach(stream.consumer);
    wake.reset();
    CHECK(during_cleanup == attached_bytes);
    CHECK(root->usage().bytes == attached_bytes);
    pin.reset();
    CHECK(root->usage().bytes == stream_bytes);
  }

  CHECK(root->usage().bytes == domain_bytes);
}

TEST_CASE("shared stream endpoints retain their domain after context close and destruction") {
  auto root = sharedBudget();
  const auto root_only = root->usage().bytes;
  FrameStream stream;
  std::size_t retained{};

  {
    auto context = take(RasterContext::create({.budget = root}));

    stream = take(context.makeFrameStream());
    retained = root->usage().bytes;
    context.close();
    CHECK(root->usage().bytes == retained);
  }

  CHECK(root->usage().bytes == retained);
  stream.consumer = {};
  CHECK(root->usage().bytes == retained);
  stream.producer = {};
  CHECK(root->usage().bytes == root_only);
}

TEST_CASE("in-flight frame wake retains shared quota beyond detach until host cleanup") {
  using Access = detail::FrameStreamAccess;
  auto root = sharedBudget();
  auto context = take(RasterContext::create({.budget = root}));
  auto stream = take(context.makeFrameStream());
  auto image = take(std::move(take(context.makeBuffer({1, 1}))).seal());
  const auto baseline = root->usage().bytes;
  std::size_t during_cleanup{};
  auto wake = std::make_shared<BudgetWake>(root, context, during_cleanup);

  REQUIRE(Access::attach(stream.consumer, context.domainId(), wake));

  const auto registered = root->usage().bytes;
  auto *blocked_wake = wake.get();
  std::atomic<bool> published{};

  wake->block.store(true);

  std::jthread publisher([&] {
    published.store(stream.producer.publish(image).has_value());
  });
  const bool entered = wake->entered.try_acquire_for(std::chrono::seconds{2});

  if (entered) {
    Access::detach(stream.consumer);
    CHECK(root->usage().bytes == registered);
    wake.reset();
  }

  blocked_wake->resume.release();
  publisher.join();
  REQUIRE(entered);
  CHECK(published.load());
  CHECK(during_cleanup == registered);
  CHECK(root->usage().bytes == baseline);
}

TEST_CASE("concurrent raster contexts and text storage share one root without overbooking") {
  constexpr std::size_t WORKERS = 8;
  auto root = sharedBudget();
  auto text_credit = take(root->reserve({8192, 1, 0, 0}));
  auto text_storage = take(SourceArena::create(std::move(text_credit)));
  auto first = take(RasterContext::create({.budget = root}));
  auto second = take(RasterContext::create({.budget = root}));
  const auto baseline = root->usage().bytes;
  auto sample = take(first.makeBuffer({1, 1}));
  const auto image_bytes = root->usage().bytes - baseline;

  sample = {};

  auto other_text = take(root->reserve({root->options().maxBytes - baseline - image_bytes, 0, 0, 0}));
  std::barrier rendezvous(static_cast<std::ptrdiff_t>(WORKERS + 1));
  std::atomic<unsigned> accepted{};
  std::atomic<unsigned> rejected{};
  std::vector<std::jthread> workers;

  for (std::size_t index = 0; index < WORKERS; ++index) {
    workers.emplace_back([&, index] {
      rendezvous.arrive_and_wait();

      auto image = (index % 2 ? first : second).makeBuffer({1, 1});

      if (image) {
        ++accepted;
      } else if (image.error().kind == RasterErrorKind::RESOURCE_LIMIT) {
        ++rejected;
      }

      rendezvous.arrive_and_wait();
      rendezvous.arrive_and_wait();
    });
  }

  rendezvous.arrive_and_wait();
  rendezvous.arrive_and_wait();
  CHECK(accepted == 1);
  CHECK(rejected == WORKERS - 1);
  CHECK(root->usage().bytes == root->options().maxBytes);
  CHECK(root->usage().pages == 1);
  CHECK(root->usage().work == 0);
  CHECK(root->usage().consumers == 0);
  rendezvous.arrive_and_wait();
  workers.clear();
  CHECK(first.usage().resources == 0);
  CHECK(second.usage().resources == 0);
  CHECK(root->usage().bytes == root->options().maxBytes - image_bytes);
}
} // namespace
