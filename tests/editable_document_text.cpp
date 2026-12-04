// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "../src/models/editable_document_text.hpp"
#include <doctest.h>
#include <portals/editable_document.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <limits>
#include <string>

namespace {
using namespace portals;
constexpr auto DISTANT = (std::uint64_t{1} << 32) + 71;

template <class T, class E> T take(std::expected<T, E> value) {
  REQUIRE(value.has_value());

  return std::move(*value);
}

class SparseLines final : public ByteDocumentProvider {
public:
  std::uint64_t revision{1};
  bool immutable{true};
  bool includeLineBreak{true};
  bool regionalTail{};
  std::size_t maxReply{std::numeric_limits<std::size_t>::max()};
  std::optional<std::uint64_t> end;
  std::optional<DocumentError> readFailure;
  std::uint64_t lastOffset{};
  std::size_t calls{};
  std::size_t bytes{};
  std::uint64_t lowest{std::numeric_limits<std::uint64_t>::max()};

  ByteDocumentCapabilities capabilities() const noexcept override {
    return {true, immutable, false};
  }

  std::expected<ByteDocumentMetadata, DocumentError> metadata(std::stop_token) override {
    return ByteDocumentMetadata{revision, {}};
  }

  std::expected<ByteReadResult, DocumentError> read(const ByteReadCommand &command, std::span<std::byte> destination,
                                                    std::stop_token) override {
    if (readFailure) {
      return std::unexpected(*readFailure);
    }

    if (command.dataRevision != revision) {
      return std::unexpected(DocumentError{SourceError::REVISION_CHANGED, {}, {}});
    }

    if (end && command.offset > *end) {
      return std::unexpected(DocumentError{SourceError::INVALID_ARGUMENT, {}, {}});
    }

    const auto capacity = std::min(destination.size(), maxReply);
    const auto count =
      end ? static_cast<std::size_t>(std::min<std::uint64_t>(capacity, *end - command.offset)) : capacity;

    lastOffset = command.offset;
    ++calls;
    bytes += count;
    lowest = std::min(lowest, command.offset);

    for (std::size_t i = 0; i < count; ++i) {
      constexpr std::array REGIONAL{std::byte{0xf0}, std::byte{0x9f}, std::byte{0x87}, std::byte{0xa6}};
      const auto position = command.offset + i;

      destination[i] = regionalTail && position >= 8
                         ? REGIONAL[(position - 8) % REGIONAL.size()]
                         : (includeLineBreak && position == DISTANT - 1 ? std::byte{'\n'} : std::byte{'x'});
    }

    return ByteReadResult{count, end && command.offset + count == *end};
  }
};

class ShortMemory final : public ByteDocumentProvider {
public:
  explicit ShortMemory(std::shared_ptr<const std::string> bytes) : inner_(std::move(bytes)) {
  }

  ByteDocumentCapabilities capabilities() const noexcept override {
    return inner_.capabilities();
  }

  std::expected<ByteDocumentMetadata, DocumentError> metadata(std::stop_token stop) override {
    return inner_.metadata(stop);
  }

  std::expected<ByteReadResult, DocumentError> read(const ByteReadCommand &command, std::span<std::byte> destination,
                                                    std::stop_token stop) override {
    return inner_.read(command, destination.first(1), stop);
  }

private:
  MemoryDocumentProvider inner_;
};

using ResolveResult = std::expected<PositionReply, SourceError>;
constexpr auto RESOLVER_READINESS_LIMIT = std::chrono::seconds(2);
constexpr auto RESOLVER_WATCHDOG_LIMIT = std::chrono::seconds(10);

class BlockingResolverProvider final : public ByteDocumentProvider {
public:
  explicit BlockingResolverProvider(std::shared_future<void> release) : release_(std::move(release)) {
  }

  std::promise<void> entered;
  std::atomic<bool> watchdogExpired{};

  ByteDocumentCapabilities capabilities() const noexcept override {
    return {true, true, false};
  }

  std::expected<ByteDocumentMetadata, DocumentError> metadata(std::stop_token) override {
    return ByteDocumentMetadata{1, 1};
  }

  std::expected<ByteReadResult, DocumentError> read(const ByteReadCommand &, std::span<std::byte> destination,
                                                    std::stop_token) override {
    entered.set_value();

    if (release_.wait_for(RESOLVER_WATCHDOG_LIMIT) != std::future_status::ready) {
      watchdogExpired = true;

      return std::unexpected(DocumentError{SourceError::IO_ERROR, {}, {}});
    }

    destination.front() = std::byte{'x'};

    return ByteReadResult{1, true};
  }

private:
  std::shared_future<void> release_;
};

// Created after the futures, so even an assertion/exception releases the provider
// before future destruction. A broken cleanup exits this test process instead of joining forever.
class ResolverWorkerCleanup {
public:
  ResolverWorkerCleanup(std::promise<void> &release, std::future<ResolveResult> &first,
                        std::future<ResolveResult> &second) noexcept
      : release_(release), first_(first), second_(second) {
  }

  ~ResolverWorkerCleanup() {
    release();

    for (auto *future : {&first_, &second_}) {
      if (future->valid() && future->wait_for(RESOLVER_WATCHDOG_LIMIT) != std::future_status::ready) {
        std::fputs("Resolver fixture workers did not finish after barrier release\n", stderr);
        std::fflush(stderr);
        std::_Exit(EXIT_FAILURE);
      }
    }
  }

  void release() noexcept {
    if (!released_) {
      released_ = true;

      try {
        release_.set_value();
      } catch (...) {
      }
    }
  }

private:
  std::promise<void> &release_;
  std::future<ResolveResult> &first_;
  std::future<ResolveResult> &second_;
  bool released_{};
};

std::shared_ptr<EditableDocument> memory(std::string bytes, const std::shared_ptr<SourceBudget> &budget,
                                         std::size_t readBound = 64 * 1024) {
  auto provider = std::make_shared<MemoryDocumentProvider>(std::make_shared<const std::string>(bytes));

  return take(EditableDocument::create(provider, budget, {readBound}));
}

bool oracleBoundary(const GraphemeText &text, std::size_t byte) {
  return byte == text.bytes().size() || std::ranges::any_of(text.graphemes(), [byte](const Grapheme &cluster) {
           return cluster.byte_begin == byte;
         });
}

std::expected<EditableTextProofProgress, EditableTextProofError>
finish(const EditableDocument &document, EditableTextProof &proof, std::size_t maxStepBytes) {
  std::uint64_t previous{};

  for (std::size_t step = 0; step < 10000; ++step) {
    auto progress = document.advanceTextProof(proof);

    if (!progress) {
      return std::unexpected(progress.error());
    }

    CHECK(progress->bytesRead <= maxStepBytes);
    CHECK(progress->bytesProcessed <= maxStepBytes);
    CHECK(progress->examinedBytes >= previous);

    if (progress->state == EditableTextProofState::READY) {
      return *progress;
    }

    CHECK(progress->examinedBytes > previous);
    previous = progress->examinedBytes;
  }

  FAIL("Proof made no finite completion within the fixture bound");

  return std::unexpected(EditableTextProofError{});
}
} // namespace

TEST_CASE("editable text exact boundaries agree with Unicode oracle across page partitions") {
  const std::string bytes = "a\r\ne\xcc\x81"
                            "\xf0\x9f\x87\xa6\xf0\x9f\x87\xa7\xf0\x9f\x87\xa8"
                            "\xf0\x9f\x91\xa9\xcc\x81\xe2\x80\x8d\xf0\x9f\x91\xa9"
                            "\xe0\xa4\x95\xe0\xa5\x8d\xe0\xa4\x95"
                            "z";
  auto oracle = take(GraphemeText::from(bytes));
  auto budget = take(SourceBudget::create());

  for (std::size_t partition = 1; partition <= 11; ++partition) {
    auto document = memory(bytes, budget, partition);
    const auto version = take(document->observe()).version;

    for (std::size_t offset = 0; offset <= bytes.size(); ++offset) {
      CAPTURE(partition);
      CAPTURE(offset);

      auto proof = take(document->beginTextProof(version, offset, offset, {partition, 1024}));
      auto result = finish(*document, proof, partition);

      if (oracleBoundary(oracle, offset)) {
        REQUIRE(result.has_value());
        CHECK(result->state == EditableTextProofState::READY);
      } else {
        REQUIRE_FALSE(result.has_value());
        CHECK(result.error().textKind == TextErrorKind::NOT_BOUNDARY);
        CHECK(result.error().byteOffset == offset);
      }
    }
  }
}

TEST_CASE("editable text distant finite proof does not discover unknown total or scan prefix") {
  auto budget = take(SourceBudget::create());
  auto provider = std::make_shared<SparseLines>();
  auto document = take(EditableDocument::create(provider, budget, {7}));
  const auto version = take(document->observe()).version;
  auto proof = take(document->beginTextProof(version, DISTANT, DISTANT + 4, {7, 1024}));
  auto progress = finish(*document, proof, 7);

  REQUIRE(progress.has_value());
  CHECK(progress->state == EditableTextProofState::READY);
  CHECK(provider->lowest >= DISTANT - 7);
  CHECK(provider->bytes < 64);

  const auto mark = take(ModelBookmark::create(version.resource, {PositionKind::TEXT, {}, DISTANT, version.revision}));
  const PositionRequest request{{3, 5}, version.revision, 1, mark};
  bool exact{};

  for (std::size_t step = 0; step < 20; ++step) {
    const auto reply = take(document->resolve(request));

    REQUIRE(positionReplyMatches(request, reply));

    if (reply.state == PositionResolution::EXACT) {
      CHECK(reply.position.offset == DISTANT);
      exact = true;

      break;
    }

    CHECK(reply.state == PositionResolution::PENDING);
  }

  CHECK(exact);
  CHECK_FALSE(take(document->observe()).byteExtent.has_value());
}

TEST_CASE("editable text long clusters are resumable and admission refuses whole cluster") {
  std::string bytes = "e";

  for (std::size_t i = 0; i < 80; ++i) {
    bytes += "\xcc\x81";
  }

  bytes += "x";

  auto budget = take(SourceBudget::create());
  auto document = memory(bytes, budget, 3);
  const auto version = take(document->observe()).version;
  auto admitted = take(document->beginTextProof(version, 0, bytes.size() - 1, {3, 512}));

  REQUIRE(finish(*document, admitted, 3).has_value());

  auto refused = take(document->beginTextProof(version, 0, bytes.size() - 1, {3, 32}));
  auto result = finish(*document, refused, 3);

  REQUIRE_FALSE(result.has_value());
  CHECK(result.error().textKind == TextErrorKind::CLUSTER_LIMIT);
  CHECK(result.error().byteOffset == 0);
}

TEST_CASE("editable text malformed queried scalar is located without certifying suffix") {
  auto budget = take(SourceBudget::create());
  auto document = memory("ok\nA\xf0\x80\x80\x80"
                         "tail",
                         budget, 1);
  const auto version = take(document->observe()).version;
  auto valid = take(document->beginTextProof(version, 0, 1, {1, 128}));

  REQUIRE(finish(*document, valid, 1).has_value());

  auto invalid = take(document->beginTextProof(version, 3, 8, {1, 128}));
  auto result = finish(*document, invalid, 1);

  REQUIRE_FALSE(result.has_value());
  CHECK(result.error().textKind == TextErrorKind::INVALID_UTF8);
  CHECK(result.error().byteOffset == 4);
}

TEST_CASE("editable text owners retain charged cancellation and release active slots when ready") {
  auto budget = take(SourceBudget::create());
  auto document = memory("one long line without reset", budget, 1);
  const auto version = take(document->observe()).version;
  const auto before = budget->usage();

  {
    auto proof = take(document->beginTextProof(version, 8, 8, {1, 128}));

    CHECK(budget->usage().work == before.work + 1);
    CHECK(budget->usage().bytes > before.bytes);

    const auto charged = budget->usage();
    std::stop_source stop;

    stop.request_stop();

    auto cancelled = document->advanceTextProof(proof, stop.get_token());

    REQUIRE_FALSE(cancelled.has_value());
    CHECK(cancelled.error().source.code == SourceError::CANCELLED);
    CHECK(budget->usage().bytes == charged.bytes);
    CHECK(budget->usage().work == charged.work);
  }

  CHECK(budget->usage().bytes == before.bytes);
  CHECK(budget->usage().work == before.work);

  {
    auto proof = take(document->beginTextProof(version, 0, 0, {1, 128}));

    REQUIRE(finish(*document, proof, 1).has_value());
    CHECK(budget->usage().work == before.work);
    CHECK(budget->usage().bytes > before.bytes);
  }

  CHECK(budget->usage().bytes == before.bytes);
}

TEST_CASE("editable text continuations reject foreign model and exact version mismatches") {
  auto budget = take(SourceBudget::create());
  auto document = memory("abcd", budget, 1);
  auto foreign = memory("abcd", budget, 1);
  auto version = take(document->observe()).version;
  auto proof = take(document->beginTextProof(version, 2, 2, {1, 128}));
  auto wrongOwner = foreign->advanceTextProof(proof);

  REQUIRE_FALSE(wrongOwner.has_value());
  CHECK(wrongOwner.error().source.code == SourceError::STALE_SOURCE);
  REQUIRE(finish(*document, proof, 1).has_value());

  ++version.revision;

  auto stale = document->beginTextProof(version, 0, 0);

  REQUIRE_FALSE(stale.has_value());
  CHECK(stale.error().source.code == SourceError::REVISION_CHANGED);
}

TEST_CASE("editable resolver alternates bounded requests without discarding trusted progress") {
  auto budget = take(SourceBudget::create());
  auto document = memory(std::string(200, 'x'), budget, 3);
  const auto version = take(document->observe()).version;
  const SourceStamp session{7, 9};
  std::array requests{
    PositionRequest{session, version.revision, 1,
                    take(ModelBookmark::create(version.resource, {PositionKind::TEXT, {}, 170, version.revision}))},
    PositionRequest{SourceStamp{8, 9}, version.revision, 2,
                    take(ModelBookmark::create(version.resource, {PositionKind::TEXT, {}, 180, version.revision}))}};
  std::array<bool, 2> completed{};
  bool pending{};

  for (std::size_t iteration = 0; iteration < 1000 && (!completed[0] || !completed[1]); ++iteration) {
    const auto index = iteration % requests.size();
    auto reply = take(document->resolve(requests[index]));

    REQUIRE(positionReplyMatches(requests[index], reply));

    if (reply.state == PositionResolution::PENDING) {
      pending = true;
    } else {
      CHECK(reply.state == PositionResolution::EXACT);
      CHECK(reply.position.offset == requests[index].bookmark.position().offset);
      completed[index] = true;
    }
  }

  CHECK(pending);
  CHECK(completed[0]);
  CHECK(completed[1]);
}

TEST_CASE("partial text mapping has a proven finite domain without a fictitious total") {
  const auto resource = take(ModelResource::create());
  const detail::TextMappingDomain domain{DISTANT, DISTANT + 40, {}};
  detail::TextMappingCore map(resource, domain, {4}, 1, 1);
  const auto mark = take(map.bookmark(DISTANT + 3, PositionAffinity::FORWARD));

  CHECK_FALSE(map.domain().exactExtent.has_value());
  CHECK_FALSE(map.bookmark(DISTANT - 1, PositionAffinity::FORWARD));
  CHECK_FALSE(map.bookmark(DISTANT + 41, PositionAffinity::FORWARD));
  REQUIRE(map.edit({DISTANT + 2, 4, 1}, 2));
  CHECK(map.domain().first == DISTANT);
  CHECK(map.domain().last == DISTANT + 37);
  CHECK_FALSE(map.domain().exactExtent.has_value());

  const auto removed = take(map.map(mark, {}));

  CHECK(removed.state == PositionResolution::NEAREST);
  CHECK(removed.position.offset == DISTANT + 3);
  REQUIRE(map.traverse(1, domain));

  const auto restored = take(map.map(mark, {}));

  CHECK(restored.state == PositionResolution::EXACT);
  CHECK(restored.position.offset == DISTANT + 3);
  CHECK_FALSE(map.domain().exactExtent.has_value());
}

TEST_CASE("partial text mapping separates known total and rejects unproven splices without publication") {
  const auto resource = take(ModelResource::create());
  const detail::TextMappingDomain domain{DISTANT, DISTANT + 40, DISTANT + 1000};
  detail::TextMappingCore map(resource, domain, {4}, 1, 1);

  CHECK_FALSE(map.edit({DISTANT - 1, 1, 0}, 2));
  CHECK_FALSE(map.edit({DISTANT + 39, 2, 0}, 2));
  CHECK(map.revision() == 1);
  CHECK(map.domain() == domain);
  REQUIRE(map.edit({DISTANT + 10, 3, 7}, 2));
  CHECK(map.domain().last == DISTANT + 44);
  CHECK(map.domain().exactExtent == DISTANT + 1004);

  const detail::TextMappingDomain edge{DISTANT, std::numeric_limits<std::uint64_t>::max() - 1, {}};
  detail::TextMappingCore large(resource, edge, {1}, 1, 1);

  CHECK_FALSE(large.edit({DISTANT, 0, 2}, 2));
  CHECK(large.domain() == edge);
  CHECK(large.revision() == 1);
}

TEST_CASE("editable resolver near session progresses while distant session remains pending") {
  auto budget = take(SourceBudget::create());
  auto provider = std::make_shared<SparseLines>();

  provider->regionalTail = true;

  auto document = take(EditableDocument::create(provider, budget, {3, 2}));
  const auto version = take(document->observe()).version;
  const PositionRequest distantRequest{
    {7, 9},
    version.revision,
    1,
    take(ModelBookmark::create(version.resource, {PositionKind::TEXT, {}, DISTANT / 2, version.revision}))};
  const PositionRequest nearRequest{
    {8, 9},
    version.revision,
    1,
    take(ModelBookmark::create(version.resource, {PositionKind::TEXT, {}, 1, version.revision}))};

  CHECK(take(document->resolve(distantRequest)).state == PositionResolution::PENDING);

  bool complete{};

  for (std::size_t step = 0; step < 5; ++step) {
    const auto reply = take(document->resolve(nearRequest));

    if (reply.state == PositionResolution::EXACT) {
      CHECK(reply.position.offset == 1);
      complete = true;

      break;
    }

    CHECK(reply.state == PositionResolution::PENDING);
  }

  CHECK(complete);
  CHECK(take(document->resolve(distantRequest)).state == PositionResolution::PENDING);
}

TEST_CASE("editable RI proof propagates beyond a fixed halo and old suffix state is never reused") {
  std::string bytes;

  for (std::size_t i = 0; i < 129; ++i) {
    bytes += "\xf0\x9f\x87\xa6";
  }

  auto budget = take(SourceBudget::create());
  auto document = memory(bytes, budget, 7);
  const auto version = take(document->observe()).version;
  auto proof = take(document->beginTextProof(version, 512, 512, {7, 32}));

  REQUIRE(finish(*document, proof, 7).has_value());

  auto inner = take(document->beginTextProof(version, 508, 508, {7, 32}));
  auto result = finish(*document, inner, 7);

  REQUIRE_FALSE(result.has_value());
  CHECK(result.error().textKind == TextErrorKind::NOT_BOUNDARY);

  detail::EditableTextScanner scanner(version, 0, 8, {7, 32}, nullptr);
  const auto data = std::as_bytes(std::span(bytes.data(), bytes.size()));

  scanner.consume(data);

  REQUIRE(scanner.phase == detail::EditableTextScanner::Phase::READY);

  const auto checkpoint = scanner.checkpoint();
  auto changed = version;

  ++changed.revision;

  CHECK(checkpoint.reusable(version, {1, 32}, 100));
  CHECK_FALSE(checkpoint.reusable(changed, {7, 32}, 100));

  changed = version;
  ++changed.resource.lineage;

  CHECK_FALSE(checkpoint.reusable(changed, {7, 32}, 100));
  CHECK_FALSE(checkpoint.reusable(version, {7, 31}, 100));
}

TEST_CASE("editable text rejects malformed scalar forms and truncated EOF across pages") {
  const std::array invalid{std::string("\x80"),         std::string("\xc0\xaf"),         std::string("\xe0\x80\xaf"),
                           std::string("\xed\xa0\x80"), std::string("\xf4\x90\x80\x80"), std::string("\xe2\x82"),
                           std::string("\xf0\x9f\x91")};
  auto budget = take(SourceBudget::create());

  for (const auto &suffix : invalid) {
    for (std::size_t partition = 1; partition <= 4; ++partition) {
      auto document = memory("ok\n" + suffix, budget, partition);
      const auto version = take(document->observe()).version;
      auto proof = take(document->beginTextProof(version, 3, 3 + suffix.size(), {partition, 128}));
      auto result = finish(*document, proof, partition);

      REQUIRE_FALSE(result.has_value());
      CHECK(result.error().textKind == TextErrorKind::INVALID_UTF8);
      CHECK(result.error().byteOffset == 3);
    }
  }
}

TEST_CASE("editable text shared budget admits another active proof after READY while retaining bytes") {
  SourceBudgetOptions limits;

  limits.maxWork = 1;

  auto budget = take(SourceBudget::create(limits));
  auto document = memory("ab", budget, 1);
  const auto version = take(document->observe()).version;
  auto first = take(document->beginTextProof(version, 0, 0, {1, 128}));
  auto blocked = document->beginTextProof(version, 1, 1, {1, 128});

  REQUIRE_FALSE(blocked.has_value());
  CHECK(blocked.error().source.code == SourceError::WOULD_BLOCK);
  REQUIRE(blocked.error().source.budgetDemand.has_value());
  CHECK(blocked.error().source.budgetDemand->work == 1);
  REQUIRE(finish(*document, first, 1).has_value());

  const auto retained = budget->usage().bytes;
  auto second = take(document->beginTextProof(version, 1, 1, {1, 128}));

  CHECK(budget->usage().bytes > retained);
  REQUIRE(finish(*document, second, 1).has_value());
}

TEST_CASE("editable resolver supersedes obsolete generation only within its own session") {
  auto budget = take(SourceBudget::create());
  auto document = memory(std::string(200, 'x'), budget, 3);
  const auto version = take(document->observe()).version;
  const auto mark = [&](std::uint64_t offset) {
    return take(ModelBookmark::create(version.resource, {PositionKind::TEXT, {}, offset, version.revision}));
  };
  const PositionRequest old{{7, 9}, version.revision, 1, mark(170)};
  const PositionRequest current{{7, 9}, version.revision, 2, mark(1)};

  CHECK(take(document->resolve(old)).state == PositionResolution::PENDING);

  bool complete{};

  for (std::size_t step = 0; step < 5; ++step) {
    const auto reply = take(document->resolve(current));

    if (reply.state == PositionResolution::EXACT) {
      complete = true;

      break;
    }

    CHECK(reply.state == PositionResolution::PENDING);
  }

  CHECK(complete);
  CHECK(take(document->resolve(old)).state == PositionResolution::UNAVAILABLE);

  std::stop_source obsoleteJob;

  obsoleteJob.request_stop();

  REQUIRE_FALSE(document->resolve(old, obsoleteJob.get_token()).has_value());
  CHECK(take(document->resolve(current)).state == PositionResolution::EXACT);
}

TEST_CASE("editable text source revision conflict rejects continuation without local mutation") {
  auto budget = take(SourceBudget::create());
  auto provider = std::make_shared<SparseLines>();

  provider->immutable = false;

  auto document = take(EditableDocument::create(provider, budget, {3}));
  const auto before = take(document->observe());
  auto proof = take(document->beginTextProof(before.version, DISTANT / 2, DISTANT / 2, {3, 128}));

  REQUIRE(document->advanceTextProof(proof).has_value());

  ++provider->revision;

  auto result = document->advanceTextProof(proof);

  REQUIRE_FALSE(result.has_value());
  CHECK(result.error().source.code == SourceError::REVISION_CHANGED);

  const auto after = take(document->observe());

  CHECK(after.version == before.version);
  CHECK(after.contentState == before.contentState);
  REQUIRE(after.sourceFailure.has_value());
  CHECK(after.sourceFailure->code == SourceError::REVISION_CHANGED);
}

TEST_CASE("editable text retry peak includes live proof and excludes pinned model credit") {
  auto budget = take(SourceBudget::create());
  auto provider = std::make_shared<SparseLines>();
  auto document = take(EditableDocument::create(provider, budget, {3}));
  const auto before = budget->usage();
  const auto version = take(document->observe()).version;
  auto proof = take(document->beginTextProof(version, 1, 1, {3, 128}));
  const auto live = budget->usage();
  DocumentError cause{SourceError::WOULD_BLOCK, {}, {}};

  cause.budgetDemand = SourceBudgetUsage{100, 1, 1, 0};
  cause.budgetPeak = SourceBudgetUsage{200, 2, 1, 0};
  provider->readFailure = cause;

  const auto result = document->advanceTextProof(proof);

  REQUIRE_FALSE(result.has_value());
  REQUIRE(result.error().source.budgetDemand.has_value());
  REQUIRE(result.error().source.budgetPeak.has_value());
  CHECK(result.error().source.budgetDemand->bytes == 100);
  CHECK(result.error().source.budgetPeak->bytes == 200 + live.bytes - before.bytes);
  CHECK(result.error().source.budgetPeak->work == 2);
  CHECK(result.error().source.budgetPeak->pages == 2);
}

TEST_CASE("editable resolver snaps inside a real cluster by affinity while exact write proof refuses") {
  auto budget = take(SourceBudget::create());
  auto document = memory("e\xcc\x81z", budget, 1);
  const auto version = take(document->observe()).version;

  for (const auto offset : {std::uint64_t{1}, std::uint64_t{2}}) {
    for (const auto affinity : {PositionAffinity::FORWARD, PositionAffinity::BACKWARD}) {
      const PositionRequest request{
        {offset + 10, 9},
        version.revision,
        affinity == PositionAffinity::FORWARD ? 1u : 2u,
        take(ModelBookmark::create(version.resource, {PositionKind::TEXT, {}, offset, version.revision, affinity}))};
      bool complete{};

      for (std::size_t step = 0; step < 20; ++step) {
        const auto reply = take(document->resolve(request));

        REQUIRE(positionReplyMatches(request, reply));

        if (reply.state != PositionResolution::PENDING) {
          CHECK(reply.state == PositionResolution::NEAREST);
          CHECK(reply.position.offset == (affinity == PositionAffinity::FORWARD ? 3 : 0));
          complete = true;

          break;
        }
      }

      CHECK(complete);
    }

    auto exact = take(document->beginTextProof(version, offset, offset, {1, 128}));
    const auto refused = finish(*document, exact, 1);

    REQUIRE_FALSE(refused.has_value());
    CHECK(refused.error().textKind == TextErrorKind::NOT_BOUNDARY);
    CHECK(refused.error().byteOffset == offset);
  }
}

TEST_CASE("editable text rejects an unknown-total range when reverse discovery first observes EOF") {
  auto budget = take(SourceBudget::create());
  auto provider = std::make_shared<SparseLines>();

  provider->end = 3;

  auto document = take(EditableDocument::create(provider, budget, {1}));
  const auto version = take(document->observe()).version;
  auto proof = take(document->beginTextProof(version, 4, 4, {1, 128}));
  const auto result = document->advanceTextProof(proof);

  REQUIRE_FALSE(result.has_value());
  CHECK(result.error().source.code == SourceError::INVALID_ARGUMENT);
  CHECK_FALSE(result.error().textKind.has_value());
  CHECK(take(document->observe()).byteExtent == 3);
}

TEST_CASE("editable resolver incompatible receipt keeps the requested resource qualification") {
  auto budget = take(SourceBudget::create());
  auto document = memory("a", budget);
  auto foreign = memory("b", budget);
  const auto foreignVersion = take(foreign->observe()).version;
  const PositionRequest request{
    {3, 7},
    1,
    1,
    take(ModelBookmark::create(foreignVersion.resource, {PositionKind::TEXT, {}, 0, foreignVersion.revision}))};
  const auto reply = take(document->resolve(request));

  CHECK(reply.state == PositionResolution::INCOMPATIBLE);
  CHECK(positionReplyMatches(request, reply));
  CHECK(reply.resource == foreignVersion.resource);
}

TEST_CASE("editable resolver pending intent has no idle work credit and abandoned slot is replaceable") {
  SourceBudgetOptions limits;

  limits.maxWork = 1;

  auto budget = take(SourceBudget::create(limits));
  auto provider = std::make_shared<SparseLines>();
  auto document = take(EditableDocument::create(provider, budget, {3, 1}));
  const auto version = take(document->observe()).version;
  const auto mark = [&](std::uint64_t offset) {
    return take(ModelBookmark::create(version.resource, {PositionKind::TEXT, {}, offset, version.revision}));
  };
  const PositionRequest retired{{3, 7}, 1, 1, mark(DISTANT / 2)};
  const PositionRequest replacement{{5, 7}, 1, 1, mark(0)};
  const auto before = budget->usage();

  REQUIRE(take(document->resolve(retired)).state == PositionResolution::PENDING);
  CHECK(budget->usage().work == before.work);
  CHECK(budget->usage().bytes == before.bytes);

  // The retired caller never returns. A new session must not depend on observing its lifetime.
  bool ready{};

  for (std::size_t step = 0; step < 5; ++step) {
    const auto reply = document->resolve(replacement);

    REQUIRE(reply.has_value());

    if (reply->state == PositionResolution::EXACT) {
      ready = true;

      break;
    }

    CHECK(reply->state == PositionResolution::PENDING);
  }

  CHECK(ready);
  CHECK(budget->usage().work == before.work);
  CHECK(budget->usage().bytes == before.bytes);
}

TEST_CASE("editable resolver cancellation and terminal error retire the matching intent on worker") {
  auto budget = take(SourceBudget::create());
  auto provider = std::make_shared<SparseLines>();
  auto document = take(EditableDocument::create(provider, budget, {3, 1}));
  const auto version = take(document->observe()).version;
  const auto mark = [&](std::uint64_t offset) {
    return take(ModelBookmark::create(version.resource, {PositionKind::TEXT, {}, offset, version.revision}));
  };
  const PositionRequest retired{{3, 7}, 1, 1, mark(DISTANT / 2)};
  const PositionRequest replacement{{5, 7}, 1, 1, mark(0)};

  SUBCASE("explicit cancellation") {
    REQUIRE(take(document->resolve(retired)).state == PositionResolution::PENDING);

    std::stop_source stop;

    stop.request_stop();

    const auto cancelled = document->resolve(retired, stop.get_token());

    REQUIRE_FALSE(cancelled.has_value());
    CHECK(cancelled.error() == SourceError::CANCELLED);
  }

  SUBCASE("terminal provider error") {
    provider->readFailure = DocumentError{SourceError::IO_ERROR, {}, {}};

    const auto failed = document->resolve(retired);

    REQUIRE_FALSE(failed.has_value());
    CHECK(failed.error() == SourceError::IO_ERROR);

    provider->readFailure.reset();
  }

  const auto reply = document->resolve(replacement);

  REQUIRE(reply.has_value());
  CHECK(reply->state == PositionResolution::EXACT);
  CHECK(budget->usage().work == 0);
}

TEST_CASE("editable resolver retiring one session preserves another session's bounded progress") {
  auto budget = take(SourceBudget::create());
  auto provider = std::make_shared<SparseLines>();

  provider->regionalTail = true;

  auto document = take(EditableDocument::create(provider, budget, {3, 2}));
  const auto version = take(document->observe()).version;
  const auto mark = [&](std::uint64_t offset) {
    return take(ModelBookmark::create(version.resource, {PositionKind::TEXT, {}, offset, version.revision}));
  };
  const PositionRequest retired{{3, 7}, 1, 1, mark(DISTANT / 2)};
  const PositionRequest live{{5, 7}, 1, 1, mark(170)};

  REQUIRE(take(document->resolve(retired)).state == PositionResolution::PENDING);

  for (std::size_t step = 0; step < 3; ++step) {
    REQUIRE(take(document->resolve(live)).state == PositionResolution::PENDING);
  }

  const auto previous = provider->lastOffset;
  std::stop_source stop;

  stop.request_stop();

  REQUIRE_FALSE(document->resolve(retired, stop.get_token()).has_value());
  REQUIRE(take(document->resolve(live)).state == PositionResolution::PENDING);
  CHECK(provider->lastOffset == previous - 3);
  CHECK(budget->usage().work == 0);
}

TEST_CASE("editable warm checkpoint never bypasses a newer local LF reset") {
  auto budget = take(SourceBudget::create());
  const std::string bytes = "a\xff\nb";
  auto cold = memory(bytes, budget, 1);
  auto warm = memory(bytes, budget, 1);
  const auto coldVersion = take(cold->observe()).version;
  const auto warmVersion = take(warm->observe()).version;
  auto initial = take(warm->beginTextProof(warmVersion, 0, 0, {1, 128}));

  REQUIRE(finish(*warm, initial, 1).has_value());

  auto coldProof = take(cold->beginTextProof(coldVersion, 3, 3, {1, 128}));
  auto warmProof = take(warm->beginTextProof(warmVersion, 3, 3, {1, 128}));

  REQUIRE(finish(*cold, coldProof, 1).has_value());
  REQUIRE(finish(*warm, warmProof, 1).has_value());
}

TEST_CASE("editable warm distant proof still uses nearby LF with bounded source reads") {
  auto budget = take(SourceBudget::create());
  auto provider = std::make_shared<SparseLines>();
  auto document = take(EditableDocument::create(provider, budget, {7}));
  const auto version = take(document->observe()).version;
  auto initial = take(document->beginTextProof(version, 0, 0, {7, 128}));

  REQUIRE(finish(*document, initial, 7).has_value());

  provider->bytes = 0;
  provider->lowest = std::numeric_limits<std::uint64_t>::max();

  auto proof = take(document->beginTextProof(version, DISTANT, DISTANT, {7, 128}));
  bool ready{};

  for (std::size_t step = 0; step < 20; ++step) {
    const auto progress = take(document->advanceTextProof(proof));

    if (progress.state == EditableTextProofState::READY) {
      ready = true;

      break;
    }
  }

  CHECK(ready);
  CHECK(provider->bytes < 64);
  CHECK(provider->lowest >= DISTANT - 7);
}

TEST_CASE("editable resolver owns no optional credited cache to destroy from the UI hook") {
  auto budget = take(SourceBudget::create());
  auto document = memory("ab", budget, 1);
  const auto version = take(document->observe()).version;
  const PositionRequest request{
    {3, 7}, 1, 1, take(ModelBookmark::create(version.resource, {PositionKind::TEXT, {}, 0, version.revision}))};
  const auto before = budget->usage();

  REQUIRE(take(document->resolve(request)).state == PositionResolution::EXACT);
  CHECK(budget->usage().bytes == before.bytes);
  CHECK(budget->usage().work == before.work);
  CHECK_FALSE(document->tryReleaseOptionalStorage());
  CHECK(budget->usage().bytes == before.bytes);
  CHECK(budget->usage().work == before.work);
}

TEST_CASE("editable reverse reset search does not skip an unread short-provider tail") {
  auto budget = take(SourceBudget::create());
  auto provider = std::make_shared<ShortMemory>(std::make_shared<const std::string>("a\xff\nb"));
  auto document = take(EditableDocument::create(provider, budget, {3}));
  const auto version = take(document->observe()).version;
  auto proof = take(document->beginTextProof(version, 3, 3, {3, 128}));

  REQUIRE(finish(*document, proof, 3).has_value());
}

TEST_CASE("editable pre-cancelled resolver finishes before another session releases provider I/O") {
  auto budget = take(SourceBudget::create());
  std::promise<void> release;
  auto provider = std::make_shared<BlockingResolverProvider>(release.get_future().share());
  auto entered = provider->entered.get_future();
  auto document = take(EditableDocument::create(provider, budget, {1, 2}));
  const auto version = take(document->observe()).version;
  const auto bookmark = take(ModelBookmark::create(version.resource, {PositionKind::TEXT, {}, 0, version.revision}));
  const PositionRequest active{{3, 7}, 1, 1, bookmark};
  PositionRequest cancelled{{5, 7}, 1, 1, bookmark};

  SUBCASE("no cached intent") {
  }

  SUBCASE("foreign bookmark") {
    cancelled.bookmark = take(ModelBookmark::create(take(ModelResource::create()), {PositionKind::TEXT, {}, 0, 1}));
  }

  std::stop_source stop;

  stop.request_stop();

  std::promise<void> secondStarted;
  auto started = secondStarted.get_future();
  std::future<ResolveResult> first;
  std::future<ResolveResult> second;
  ResolverWorkerCleanup cleanup(release, first, second);

  first = std::async(std::launch::async, [&] {
    return document->resolve(active);
  });

  const bool readEntered = entered.wait_for(RESOLVER_READINESS_LIMIT) == std::future_status::ready;
  bool workerStarted{};
  bool cancelledBeforeRelease{};

  if (readEntered) {
    second = std::async(std::launch::async, [&] {
      secondStarted.set_value();

      return document->resolve(cancelled, stop.get_token());
    });
    workerStarted = started.wait_for(RESOLVER_READINESS_LIMIT) == std::future_status::ready;

    if (workerStarted) {
      // This is a readiness/order check while A is deliberately held, not a latency benchmark.
      cancelledBeforeRelease = second.wait_for(RESOLVER_READINESS_LIMIT) == std::future_status::ready;
    }
  }

  cleanup.release();

  CHECK(readEntered);
  CHECK(workerStarted);
  CHECK(cancelledBeforeRelease);

  // The cleanup owner bounds all waits before future destructors, including fatal assertions.
  REQUIRE(first.wait_for(RESOLVER_WATCHDOG_LIMIT) == std::future_status::ready);
  REQUIRE(first.get().has_value());
  REQUIRE(second.valid());
  REQUIRE(second.wait_for(RESOLVER_WATCHDOG_LIMIT) == std::future_status::ready);

  const auto result = second.get();

  REQUIRE_FALSE(result.has_value());
  CHECK(result.error() == SourceError::CANCELLED);
  CHECK_FALSE(provider->watchdogExpired.load());
  CHECK(budget->usage().work == 0);
}

TEST_CASE("editable distant single-line ASCII proof uses bounded nearby context") {
  for (const auto bound : {std::size_t{1}, std::size_t{2}, std::size_t{7}}) {
    auto budget = take(SourceBudget::create());
    auto provider = std::make_shared<SparseLines>();

    provider->includeLineBreak = false;
    provider->maxReply = 1;

    auto document = take(EditableDocument::create(provider, budget, {bound}));
    const auto version = take(document->observe()).version;
    auto proof = take(document->beginTextProof(version, DISTANT, DISTANT, {bound, 128}));
    bool ready{};

    for (std::size_t step = 0; step < 24; ++step) {
      const auto progress = take(document->advanceTextProof(proof));

      CHECK(progress.bytesRead <= bound);
      CHECK(progress.bytesProcessed <= bound);

      if (progress.state == EditableTextProofState::READY) {
        ready = true;

        break;
      }
    }

    CHECK(ready);
    CHECK(provider->bytes < 24);
    CHECK(provider->lowest >= DISTANT - 16);
  }
}

TEST_CASE("editable ASCII resets preserve Unicode joins across every short-read seam") {
  const std::array prefixes{std::string("\xd8\x80"),
                            std::string("\xf0\x9f\x87\xa6\xf0\x9f\x87\xa7\xf0\x9f\x87\xa8"),
                            std::string("\xf0\x9f\x91\xa9\xe2\x80\x8d"),
                            std::string("\xe0\xa4\x95\xe0\xa5\x8d"),
                            std::string("\n"),
                            std::string()};
  const std::array suffixes{std::string("\xcc\x81"),
                            std::string("\xe2\x80\x8d\xf0\x9f\x91\xa9"),
                            std::string("\xef\xb8\x8f\xe2\x83\xa3"),
                            std::string("\xf0\x9f\x87\xa6\xf0\x9f\x87\xa7"),
                            std::string("\xe0\xa4\x95\xe0\xa5\x8d\xe0\xa4\x95"),
                            std::string()};
  auto budget = take(SourceBudget::create());

  for (const auto &prefix : prefixes) {
    for (const auto &suffix : suffixes) {
      const auto bytes = prefix + "AA" + suffix;
      const auto oracle = take(GraphemeText::from(bytes));

      for (std::size_t partition = 1; partition <= 7; ++partition) {
        auto provider = std::make_shared<ShortMemory>(std::make_shared<const std::string>(bytes));
        auto document = take(EditableDocument::create(provider, budget, {partition}));
        const auto version = take(document->observe()).version;

        for (std::size_t offset = 0; offset <= bytes.size(); ++offset) {
          CAPTURE(bytes);
          CAPTURE(partition);
          CAPTURE(offset);

          auto coldProvider = std::make_shared<ShortMemory>(std::make_shared<const std::string>(bytes));
          auto cold = take(EditableDocument::create(coldProvider, budget, {partition}));

          for (const auto &candidate : {cold, document}) {
            const auto candidateVersion = candidate == document ? version : take(candidate->observe()).version;
            auto proof = take(candidate->beginTextProof(candidateVersion, offset, offset, {partition, 128}));
            const auto result = finish(*candidate, proof, partition);

            if (oracleBoundary(oracle, offset)) {
              REQUIRE(result.has_value());
            } else {
              REQUIRE_FALSE(result.has_value());
              CHECK(result.error().textKind == TextErrorKind::NOT_BOUNDARY);
            }
          }
        }
      }
    }
  }
}

TEST_CASE("editable exact proof chooses the latest real reset without certifying skipped bytes") {
  auto budget = take(SourceBudget::create());

  const auto lateAscii = std::string("a\xff") + "AA\xcc\x81";
  const std::array cases{std::pair{std::string("AA\xff\nb"), std::uint64_t{4}}, std::pair{lateAscii, std::uint64_t{6}}};

  for (std::size_t partition = 1; partition <= 7; ++partition) {
    for (const auto &item : cases) {
      CAPTURE(partition);
      CAPTURE(item.second);

      auto document = memory(item.first, budget, partition);
      const auto version = take(document->observe()).version;
      auto proof = take(document->beginTextProof(version, item.second, item.second, {partition, 128}));

      REQUIRE(finish(*document, proof, partition).has_value());
    }

    auto joined = memory(lateAscii, budget, partition);
    const auto joinedVersion = take(joined->observe()).version;
    auto joinedProof = take(joined->beginTextProof(joinedVersion, 4, 4, {partition, 128}));
    const auto joinedResult = finish(*joined, joinedProof, partition);

    REQUIRE_FALSE(joinedResult.has_value());
    CHECK(joinedResult.error().textKind == TextErrorKind::NOT_BOUNDARY);

    auto document = memory("AA\xff", budget, partition);
    const auto version = take(document->observe()).version;
    auto proof = take(document->beginTextProof(version, 2, 2, {partition, 128}));
    const auto result = finish(*document, proof, partition);

    REQUIRE_FALSE(result.has_value());
    CHECK(result.error().textKind == TextErrorKind::INVALID_UTF8);
    CHECK(result.error().byteOffset == 2);
  }
}

TEST_CASE("editable distant ASCII edits and history do not replay the line prefix") {
  for (const auto position : {std::uint64_t{1} << 20, std::uint64_t{1} << 30, DISTANT}) {
    auto budget = take(SourceBudget::create());
    auto provider = std::make_shared<SparseLines>();

    provider->includeLineBreak = false;
    provider->maxReply = 1;

    auto document = take(EditableDocument::create(provider, budget, {7}));
    auto version = take(document->observe()).version;
    const auto publish = [&](PreparedDocumentEdit edit) {
      bool ready{};

      for (std::size_t step = 0; step < 256; ++step) {
        const auto progress = take(document->advanceEdit(edit));

        CHECK(progress.bytesRead <= 7);
        CHECK(progress.bytesProcessed <= 7);

        if (progress.state == EditableDocumentPreparationState::READY) {
          ready = true;

          break;
        }
      }

      REQUIRE(ready);

      return take(document->commitEdit(std::move(edit)));
    };

    for (const auto text : {"y", "z", "q"}) {
      CAPTURE(position);

      const auto previousReads = provider->bytes;
      const EditableTextReplacement replacement{position, position + 1, text};
      const auto edited = publish(take(document->beginEdit(version, {&replacement, 1}, {position + 1, position + 1},
                                                           TextHistoryKind::PROGRAMMATIC, {7, 128})));
      const auto undone = publish(take(document->beginUndo(edited.version, {7, 128})));
      const auto redone = publish(take(document->beginRedo(undone.version, {7, 128})));

      CHECK(redone.selection == edited.selection);
      CHECK(provider->bytes - previousReads < 512);

      version = redone.version;
    }
  }
}
