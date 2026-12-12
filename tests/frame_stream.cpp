// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>
#include <portals/frame_stream.hpp>

#include <array>
#include <atomic>
#include <barrier>
#include <limits>
#include <semaphore>
#include <thread>
#include <type_traits>

namespace {
using namespace portals;
using Access = detail::FrameStreamAccess;

template <class T> T take(std::expected<T, RasterError> result) {
  REQUIRE(result);

  return std::move(*result);
}

class ProbeWake final : public detail::FrameStreamWake {
public:
  bool reservePublication() noexcept override {
    ++reservations;

    return available;
  }

  void notify() noexcept override {
    ++notifications;
  }

  std::size_t metadataBytes() const noexcept override {
    return bytes;
  }

  bool available{true};
  std::size_t bytes{sizeof(ProbeWake)};
  std::atomic<int> reservations{};
  std::atomic<int> notifications{};
};

class BlockingWake final : public detail::FrameStreamWake {
public:
  bool reservePublication() noexcept override {
    return true;
  }

  void notify() noexcept override {
    if (block.exchange(false)) {
      // Model a thread preempted inside a bounded production signal deterministically.
      entered.release();
      resume.acquire();
    }
  }

  std::size_t metadataBytes() const noexcept override {
    return sizeof(BlockingWake);
  }

  std::atomic<bool> block{};
  std::binary_semaphore entered{0};
  std::binary_semaphore resume{0};
};

RasterImage imageFor(const RasterContext &context, std::uint8_t value = 0) {
  const std::array<std::uint8_t, 3> pixels{value, value, value};

  return take(context.copyRgb({{1, 1}, pixels.size(), pixels}));
}

static_assert(!std::is_copy_constructible_v<FrameProducer>);
static_assert(!std::is_copy_assignable_v<FrameProducer>);
static_assert(!std::is_copy_constructible_v<FrameConsumer>);
static_assert(std::is_nothrow_move_constructible_v<FrameStream>);

TEST_CASE("latest replacement retains one pin and never consumes caller images") {
  auto context = take(RasterContext::create());
  auto stream = take(context.makeFrameStream());
  auto first = imageFor(context, 1);
  auto second = imageFor(context, 2);
  auto wake = std::make_shared<ProbeWake>();

  CHECK(take(stream.producer.publish(first)) == FramePublishResult::ACCEPTED);
  CHECK(take(stream.producer.publish(second)) == FramePublishResult::REPLACED_LATEST);
  CHECK(first.valid());
  CHECK(second.valid());
  CHECK(context.usage().resources == 2);
  CHECK(context.usage().resident_bytes == 6);
  CHECK_FALSE(Access::takeLatest(stream.consumer));
  REQUIRE(Access::attach(stream.consumer, context.domainId(), wake));

  auto publication = Access::takeLatest(stream.consumer);

  REQUIRE(publication);
  CHECK(publication->sequence == 2);
  CHECK(publication->image.id() == second.id());
  CHECK_FALSE(Access::takeLatest(stream.consumer));
  CHECK(take(stream.producer.publish(first)) == FramePublishResult::ACCEPTED);
  CHECK(Access::takeLatest(stream.consumer)->sequence == 3);
}

TEST_CASE("invalid foreign and failed wake publication preserve latest and sequence") {
  auto context = take(RasterContext::create());
  auto foreign_context = take(RasterContext::create());
  auto stream = take(context.makeFrameStream());
  auto first = imageFor(context);
  auto second = imageFor(context, 2);
  auto foreign = imageFor(foreign_context);
  auto wake = std::make_shared<ProbeWake>();

  REQUIRE(Access::attach(stream.consumer, context.domainId(), wake));
  REQUIRE(stream.producer.publish(first));
  CHECK(stream.producer.publish({}).error().kind == RasterErrorKind::INVALID_ARGUMENT);
  CHECK(stream.producer.publish(foreign).error().kind == RasterErrorKind::INVALID_ARGUMENT);

  wake->available = false;

  CHECK(stream.producer.publish(second).error().kind == RasterErrorKind::RESOURCE_LIMIT);
  CHECK(stream.consumer.snapshot().last_sequence == 1);

  auto latest = Access::takeLatest(stream.consumer);

  REQUIRE(latest);
  CHECK(latest->image.id() == first.id());
  CHECK(latest->sequence == 1);
}

TEST_CASE("committed frames count publications rather than sequence gaps or repaints") {
  auto context = take(RasterContext::create());
  auto stream = take(context.makeFrameStream());
  auto wake = std::make_shared<ProbeWake>();

  REQUIRE(Access::attach(stream.consumer, context.domainId(), wake));
  CHECK(stream.consumer.snapshot().committed_frames == 0);
  CHECK(Access::markCommitted(stream.consumer, 0));
  CHECK(stream.consumer.snapshot().committed_frames == 0);

  REQUIRE(stream.producer.publish(imageFor(context)));
  auto first = Access::takeLatest(stream.consumer);

  REQUIRE(first);
  REQUIRE(Access::markCommitted(stream.consumer, first->sequence));
  CHECK(stream.consumer.snapshot().committed_frames == 1);
  REQUIRE(stream.producer.publish(imageFor(context, 2)));
  REQUIRE(stream.producer.publish(imageFor(context, 3)));
  auto latest = Access::takeLatest(stream.consumer);

  REQUIRE(latest);
  CHECK(latest->sequence == 3);
  REQUIRE(Access::markCommitted(stream.consumer, latest->sequence));
  CHECK(stream.consumer.snapshot().committed_sequence == 3);
  CHECK(stream.consumer.snapshot().committed_frames == 2);
  CHECK(Access::markCommitted(stream.consumer, latest->sequence));
  CHECK(stream.consumer.snapshot().committed_frames == 2);
  CHECK_FALSE(Access::markCommitted(stream.consumer, 2));
  CHECK_FALSE(Access::markCommitted(stream.consumer, 4));
  CHECK(stream.consumer.snapshot().committed_frames == 2);
}

TEST_CASE("first source close wins and terminal wake ignores publication exhaustion") {
  auto context = take(RasterContext::create());
  auto stream = take(context.makeFrameStream());
  auto wake = std::make_shared<ProbeWake>();
  const RasterError source_error{RasterErrorKind::INVALID_ARGUMENT, RasterErrorPhase::SOURCE, {41, 7}};

  REQUIRE(Access::attach(stream.consumer, context.domainId(), wake));

  wake->available = false;
  const auto before = wake->notifications.load();

  REQUIRE(stream.producer.fail(source_error));
  CHECK(wake->notifications == before + 1);
  CHECK(stream.producer.finish().error().kind == RasterErrorKind::ALREADY_CLOSED);
  CHECK(stream.producer.cancel().error().kind == RasterErrorKind::ALREADY_CLOSED);
  CHECK(stream.producer.publish(imageFor(context)).error().kind == RasterErrorKind::CLOSED);
  REQUIRE(Access::completePresentation(stream.consumer, FramePresentationStatus::FAILED,
                                       RasterError{RasterErrorKind::PREPARATION_FAILED, RasterErrorPhase::PREPARE}));

  auto observation = stream.consumer.snapshot();

  REQUIRE(observation.outcome);
  CHECK(observation.outcome->status == FramePresentationStatus::FAILED);
  CHECK(observation.outcome->source == FrameSourceCause::SOURCE_FAILED);
  REQUIRE(observation.outcome->source_error);
  CHECK(observation.outcome->source_error->id == source_error.id);
  CHECK(observation.outcome->source_error->phase == RasterErrorPhase::SOURCE);
  CHECK(observation.outcome->presentation_error->phase == RasterErrorPhase::PREPARE);
  CHECK_FALSE(Access::completePresentation(stream.consumer, FramePresentationStatus::CANCELLED));
}

TEST_CASE("drain requires final commit rather than an empty preparation mailbox") {
  auto context = take(RasterContext::create());
  auto stream = take(context.makeFrameStream());
  auto wake = std::make_shared<ProbeWake>();

  REQUIRE(Access::attach(stream.consumer, context.domainId(), wake));
  REQUIRE(stream.producer.publish(imageFor(context, 1)));

  auto first = Access::takeLatest(stream.consumer);

  REQUIRE(first);
  REQUIRE(stream.producer.publish(imageFor(context, 2)));
  REQUIRE(stream.producer.finish());
  CHECK_FALSE(Access::completePresentation(stream.consumer, FramePresentationStatus::DRAINED));
  CHECK(Access::markCommitted(stream.consumer, first->sequence));
  CHECK_FALSE(Access::completePresentation(stream.consumer, FramePresentationStatus::DRAINED));

  auto final = Access::takeLatest(stream.consumer);

  REQUIRE(final);
  CHECK_FALSE(Access::markCommitted(stream.consumer, final->sequence + 1));
  CHECK_FALSE(Access::completePresentation(stream.consumer, FramePresentationStatus::DRAINED));
  CHECK(Access::markCommitted(stream.consumer, final->sequence));
  CHECK_FALSE(Access::markCommitted(stream.consumer, first->sequence));
  CHECK(Access::completePresentation(stream.consumer, FramePresentationStatus::DRAINED));
  CHECK_FALSE(Access::completePresentation(stream.consumer, FramePresentationStatus::FAILED));
  CHECK(stream.consumer.snapshot().outcome->status == FramePresentationStatus::DRAINED);
}

TEST_CASE("zero frame attached EOF drains using the reserved terminal path") {
  auto context = take(RasterContext::create());
  auto stream = take(context.makeFrameStream());
  auto wake = std::make_shared<ProbeWake>();

  REQUIRE(Access::attach(stream.consumer, context.domainId(), wake));

  wake->available = false;

  REQUIRE(stream.producer.finish());
  CHECK(Access::completePresentation(stream.consumer, FramePresentationStatus::DRAINED));
  CHECK(stream.consumer.snapshot().outcome->source == FrameSourceCause::EOF_REACHED);
}

TEST_CASE("late EOF attachment repaints its final image without a second outcome") {
  auto context = take(RasterContext::create());
  auto stream = take(context.makeFrameStream());
  auto image = imageFor(context, 42);
  const auto id = image.id();

  REQUIRE(stream.producer.publish(image));

  image = {};

  REQUIRE(stream.producer.finish());
  CHECK(stream.consumer.snapshot().outcome->status == FramePresentationStatus::SKIPPED_NOT_ATTACHED);
  CHECK(context.usage().resources == 1);

  auto wake = std::make_shared<ProbeWake>();

  REQUIRE(Access::attach(stream.consumer, context.domainId(), wake));

  auto publication = Access::takeLatest(stream.consumer);

  REQUIRE(publication);
  CHECK(publication->image.id() == id);
  CHECK(Access::markCommitted(stream.consumer, publication->sequence));
  CHECK_FALSE(Access::completePresentation(stream.consumer, FramePresentationStatus::DRAINED));
  CHECK(stream.consumer.snapshot().outcome->status == FramePresentationStatus::SKIPPED_NOT_ATTACHED);
  CHECK(Access::attach(stream.consumer, context.domainId(), wake).error().kind == RasterErrorKind::ALREADY_ATTACHED);
}

TEST_CASE("attachment failures preserve the single attachment and latched image") {
  auto context = take(RasterContext::create());
  auto stream = take(context.makeFrameStream());
  auto image = imageFor(context);
  auto wake = std::make_shared<ProbeWake>();
  const auto baseline = context.usage().metadata_bytes;

  REQUIRE(stream.producer.publish(image));
  CHECK(Access::attach(stream.consumer, context.domainId() + 1, wake).error().kind ==
        RasterErrorKind::INVALID_ARGUMENT);
  CHECK(Access::attach(stream.consumer, context.domainId(), {}).error().kind == RasterErrorKind::INVALID_ARGUMENT);

  wake->available = false;

  CHECK(Access::attach(stream.consumer, context.domainId(), wake).error().kind == RasterErrorKind::RESOURCE_LIMIT);
  CHECK_FALSE(stream.consumer.snapshot().attached);
  CHECK(context.usage().metadata_bytes == baseline);

  wake->available = true;

  REQUIRE(Access::attach(stream.consumer, context.domainId(), wake));
  CHECK(Access::takeLatest(stream.consumer)->image.id() == image.id());
}

TEST_CASE("endpoint destruction preserves abandoned cause and closes consumer admission") {
  auto context = take(RasterContext::create());
  auto stream = take(context.makeFrameStream());

  stream.producer = {};

  auto observation = stream.consumer.snapshot();

  CHECK(observation.source == FrameSourceCause::SOURCE_ABANDONED);
  CHECK(observation.outcome->status == FramePresentationStatus::FAILED);

  auto second = take(context.makeFrameStream());
  auto image = imageFor(context);

  REQUIRE(second.producer.publish(image));

  second.consumer = {};

  CHECK(second.producer.publish(image).error().kind == RasterErrorKind::CLOSED);
  CHECK(second.producer.finish().error().kind == RasterErrorKind::ALREADY_CLOSED);
}

TEST_CASE("hidden EOF and retirement preserve exactly one owning result") {
  auto context = take(RasterContext::create());
  auto stream = take(context.makeFrameStream());
  auto wake = std::make_shared<ProbeWake>();

  REQUIRE(Access::attach(stream.consumer, context.domainId(), wake));
  CHECK_FALSE(Access::completePresentation(stream.consumer, FramePresentationStatus::SKIPPED_NOT_VISIBLE));
  REQUIRE(stream.producer.finish());
  CHECK(Access::completePresentation(stream.consumer, FramePresentationStatus::SKIPPED_NOT_VISIBLE));

  Access::detach(stream.consumer);

  CHECK_FALSE(stream.consumer.snapshot().consumer_alive);
  CHECK(stream.consumer.snapshot().outcome->status == FramePresentationStatus::SKIPPED_NOT_VISIBLE);
  CHECK_FALSE(Access::completePresentation(stream.consumer, FramePresentationStatus::DRAINED));
}

TEST_CASE("channel and retained wake ownership share domain metadata admission") {
  auto probe = take(RasterContext::create());
  const auto domain_bytes = probe.usage().metadata_bytes;
  auto measured = take(probe.makeFrameStream());
  const auto channel_bytes = probe.usage().metadata_bytes - domain_bytes;
  auto wake = std::make_shared<ProbeWake>();

  REQUIRE(Access::attach(measured.consumer, probe.domainId(), wake));

  const auto attached_bytes = probe.usage().metadata_bytes;
  RasterOptions options;

  options.max_metadata_bytes = domain_bytes + channel_bytes - 1;

  auto limited = take(RasterContext::create(options));

  CHECK(limited.makeFrameStream().error().kind == RasterErrorKind::RESOURCE_LIMIT);
  CHECK(limited.usage().metadata_bytes == domain_bytes);

  options.max_metadata_bytes = attached_bytes - 1;

  auto attach_limited = take(RasterContext::create(options));
  auto stream = take(attach_limited.makeFrameStream());
  const auto before = attach_limited.usage().metadata_bytes;

  CHECK(Access::attach(stream.consumer, attach_limited.domainId(), wake).error().kind ==
        RasterErrorKind::RESOURCE_LIMIT);
  CHECK(attach_limited.usage().metadata_bytes == before);

  wake->bytes = std::numeric_limits<std::size_t>::max();

  CHECK(Access::attach(stream.consumer, attach_limited.domainId(), wake).error().kind ==
        RasterErrorKind::RESOURCE_LIMIT);

  Access::detach(measured.consumer);

  CHECK(probe.usage().metadata_bytes == domain_bytes + channel_bytes);

  measured = {};

  CHECK(probe.usage().metadata_bytes == domain_bytes);
}

TEST_CASE("publish and source close serialize without losing the terminal wake") {
  auto context = take(RasterContext::create());
  auto stream = take(context.makeFrameStream());
  auto wake = std::make_shared<ProbeWake>();
  auto image = imageFor(context);
  std::barrier start(2);
  bool accepted{};

  REQUIRE(Access::attach(stream.consumer, context.domainId(), wake));

  std::thread producer([&] {
    start.arrive_and_wait();
    accepted = stream.producer.publish(image).has_value();
  });

  start.arrive_and_wait();

  REQUIRE(stream.producer.finish());

  producer.join();

  const auto observation = stream.consumer.snapshot();

  CHECK(observation.source == FrameSourceCause::EOF_REACHED);
  CHECK(observation.last_sequence == (accepted ? 1 : 0));
  CHECK(wake->notifications >= 2);
}

TEST_CASE("in flight signal retains its metadata reservation across consumer retirement") {
  auto context = take(RasterContext::create());
  auto stream = take(context.makeFrameStream());
  auto wake = std::make_shared<BlockingWake>();
  const auto channel_bytes = context.usage().metadata_bytes;

  REQUIRE(Access::attach(stream.consumer, context.domainId(), wake));

  const auto attached_bytes = context.usage().metadata_bytes;

  wake->block = true;

  std::thread source([&] {
    (void)stream.producer.finish();
  });

  wake->entered.acquire();
  Access::detach(stream.consumer);

  CHECK(context.usage().metadata_bytes == attached_bytes);
  CHECK(stream.consumer.snapshot().outcome->status == FramePresentationStatus::CANCELLED);
  CHECK(stream.consumer.snapshot().outcome->source == FrameSourceCause::EOF_REACHED);

  wake->resume.release();
  source.join();

  CHECK(context.usage().metadata_bytes == channel_bytes);
}

TEST_CASE("domain closure preserves admitted latest while rejecting new admission") {
  auto context = take(RasterContext::create());
  auto stream = take(context.makeFrameStream());
  auto image = imageFor(context);
  auto wake = std::make_shared<ProbeWake>();

  REQUIRE(Access::attach(stream.consumer, context.domainId(), wake));
  REQUIRE(stream.producer.publish(image));

  context.close();

  CHECK(context.makeFrameStream().error().kind == RasterErrorKind::CLOSED);
  CHECK(stream.producer.publish(image).error().kind == RasterErrorKind::CLOSED);
  CHECK(stream.consumer.snapshot().last_sequence == 1);

  auto latest = Access::takeLatest(stream.consumer);

  REQUIRE(latest);
  CHECK(latest->image.id() == image.id());
  REQUIRE(stream.producer.finish());
  CHECK(Access::markCommitted(stream.consumer, latest->sequence));
  CHECK(Access::completePresentation(stream.consumer, FramePresentationStatus::DRAINED));
}

TEST_CASE("host attachment reserves metadata before construction and transfers its charge once") {
  auto context = take(RasterContext::create());
  auto stream = take(context.makeFrameStream());
  const auto baseline = context.usage().metadata_bytes;

  {
    auto abandoned = take(Access::reserveAttachment(stream.consumer, context.domainId(), sizeof(ProbeWake)));

    CHECK(abandoned.valid());
    CHECK(context.usage().metadata_bytes > baseline);
  }

  CHECK(context.usage().metadata_bytes == baseline);

  auto reservation = take(Access::reserveAttachment(stream.consumer, context.domainId(), sizeof(ProbeWake)));
  const auto reserved_bytes = context.usage().metadata_bytes;
  auto wake = std::make_shared<ProbeWake>();

  REQUIRE(Access::attach(stream.consumer, std::move(reservation), wake));
  CHECK_FALSE(reservation.valid());
  CHECK(context.usage().metadata_bytes == reserved_bytes);
  CHECK(stream.consumer.snapshot().attached);
  Access::detach(stream.consumer);
  CHECK(context.usage().metadata_bytes == baseline);
}

TEST_CASE("rejected prepaid host admission preserves latest and permits retry") {
  auto context = take(RasterContext::create());
  auto stream = take(context.makeFrameStream());
  auto image = imageFor(context);

  REQUIRE(stream.producer.publish(image));

  const auto baseline = context.usage().metadata_bytes;
  auto too_large =
    Access::reserveAttachment(stream.consumer, context.domainId(), std::numeric_limits<std::size_t>::max());

  CHECK_FALSE(too_large);
  CHECK(too_large.error().kind == RasterErrorKind::RESOURCE_LIMIT);
  CHECK(context.usage().metadata_bytes == baseline);
  CHECK(stream.consumer.snapshot().last_sequence == 1);
  CHECK_FALSE(stream.consumer.snapshot().attached);

  auto reservation = take(Access::reserveAttachment(stream.consumer, context.domainId(), sizeof(ProbeWake)));

  REQUIRE(stream.producer.finish());
  REQUIRE(Access::attach(stream.consumer, std::move(reservation), std::make_shared<ProbeWake>()));

  auto latest = Access::takeLatest(stream.consumer);

  REQUIRE(latest);
  CHECK(latest->image.id() == image.id());
  REQUIRE(stream.consumer.snapshot().outcome);
  CHECK(stream.consumer.snapshot().outcome->status == FramePresentationStatus::SKIPPED_NOT_ATTACHED);
}

TEST_CASE("host metadata pin outlives detach and does not double charge attachment") {
  auto context = take(RasterContext::create());
  auto stream = take(context.makeFrameStream());
  const auto baseline = context.usage().metadata_bytes;
  auto reservation = take(Access::reserveAttachment(stream.consumer, context.domainId(), sizeof(ProbeWake)));
  auto host_storage = reservation.metadataPin();
  const auto reserved = context.usage().metadata_bytes;

  REQUIRE(Access::attach(stream.consumer, std::move(reservation), std::make_shared<ProbeWake>()));
  Access::detach(stream.consumer);
  CHECK(context.usage().metadata_bytes == reserved);

  host_storage.reset();
  CHECK(context.usage().metadata_bytes == baseline);
}
} // namespace
