// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>
#include <portals/editable_document.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <future>
#include <limits>
#include <system_error>
#include <thread>

namespace {
using namespace portals;
constexpr auto DISTANT_OFFSET = (std::uint64_t{1} << 32) + 71;
constexpr std::size_t READ_BOUND = 17;

template <class T, class E> T take(std::expected<T, E> value) {
  REQUIRE(value.has_value());

  return std::move(*value);
}

template <class T, class E> E refusal(std::expected<T, E> value) {
  REQUIRE_FALSE(value.has_value());

  return value.error();
}

template <class F> auto worker(F &&function) {
  return std::async(std::launch::async, std::forward<F>(function)).get();
}

class Baseline final : public ByteDocumentProvider {
public:
  std::atomic<std::size_t> metadataCalls{};
  std::atomic<std::size_t> readCalls{};
  std::atomic<std::size_t> lastDestination{};
  std::atomic<std::uint64_t> lastOffset{};
  std::atomic<bool> overlapping{};
  std::uint64_t revision{29};
  std::uint64_t extent{DISTANT_OFFSET + 1024};
  std::size_t shortRead{READ_BOUND};
  bool knownExtent{};
  bool seekable{true};
  bool oversized{};
  bool empty{};
  bool forceFinal{};
  bool omitFinal{};
  bool changeDuringRead{};
  bool throwAllocation{};
  bool throwCallback{};
  std::stop_source *cancelDuringRead{};
  std::optional<DocumentError> metadataFailure;
  std::optional<DocumentError> readFailure;

  std::optional<SourceCredit> optionalCache;
  std::atomic_flag cacheBusy = ATOMIC_FLAG_INIT;

  bool tryReleaseOptionalStorage() noexcept override {
    if (cacheBusy.test_and_set(std::memory_order_acquire)) {
      return false;
    }

    const bool released = optionalCache.has_value();

    optionalCache.reset();
    cacheBusy.clear(std::memory_order_release);

    return released;
  }

  ByteDocumentCapabilities capabilities() const noexcept override {
    return {seekable, false, false};
  }

  std::expected<ByteDocumentMetadata, DocumentError> metadata(std::stop_token) override {
    Callback call(*this);

    ++metadataCalls;

    if (metadataFailure) {
      return std::unexpected(*metadataFailure);
    }

    return ByteDocumentMetadata{revision, knownExtent ? std::optional(extent) : std::nullopt};
  }

  std::expected<ByteReadResult, DocumentError> read(const ByteReadCommand &command, std::span<std::byte> destination,
                                                    std::stop_token) override {
    Callback call(*this);

    ++readCalls;
    lastDestination = destination.size();
    lastOffset = command.offset;

    if (throwAllocation) {
      throw std::bad_alloc();
    }

    if (throwCallback) {
      throw 1;
    }

    if (readFailure) {
      return std::unexpected(*readFailure);
    }

    if (command.dataRevision != revision) {
      return std::unexpected(DocumentError{SourceError::REVISION_CHANGED, {}, {}});
    }

    if (!seekable && command.offset != nextOffset_) {
      return std::unexpected(DocumentError{SourceError::UNSUPPORTED, {}, {}});
    }

    if (command.offset > extent) {
      return std::unexpected(DocumentError{SourceError::INVALID_ARGUMENT, {}, {}});
    }

    if (oversized) {
      return ByteReadResult{destination.size() + 1, false};
    }

    if (empty) {
      return ByteReadResult{0, forceFinal};
    }

    const auto count = static_cast<std::size_t>(
      std::min<std::uint64_t>(std::min(destination.size(), shortRead), extent - command.offset));

    std::fill_n(destination.data(), count, std::byte{'x'});
    nextOffset_ = command.offset + count;

    if (changeDuringRead) {
      ++revision;
    }

    if (cancelDuringRead) {
      cancelDuringRead->request_stop();
    }

    return ByteReadResult{count, (!omitFinal || count == 0) && (forceFinal || nextOffset_ == extent)};
  }

private:
  class Callback {
  public:
    explicit Callback(Baseline &provider) : provider_(provider) {
      if (provider_.active_.fetch_add(1) != 0) {
        provider_.overlapping = true;
      }

      std::this_thread::yield();
    }

    ~Callback() {
      --provider_.active_;
    }

  private:
    Baseline &provider_;
  };

  std::atomic<unsigned> active_{};
  std::uint64_t nextOffset_{};
};

EditableDocumentObservation observe(EditableDocument &document) {
  return take(worker([&] {
    return document.observe();
  }));
}

DocumentMetadata inspect(ByteDocumentSource &source) {
  return take(worker([&] {
    return source.inspect();
  }));
}

void checkCause(const DocumentError &actual, const DocumentError &expected) {
  CHECK(actual.code == expected.code);
  CHECK(actual.native == expected.native);
  REQUIRE(actual.fileFailure.has_value() == expected.fileFailure.has_value());

  if (actual.fileFailure) {
    CHECK(actual.fileFailure->error == expected.fileFailure->error);
    CHECK(actual.fileFailure->nativeCode == expected.fileFailure->nativeCode);
    CHECK(actual.fileFailure->operation == expected.fileFailure->operation);
  }
}
} // namespace

TEST_CASE("editable document creates a credited local identity without baseline I/O") {
  auto budget = take(SourceBudget::create());
  auto baseline = std::make_shared<Baseline>();
  const auto before = budget->usage();
  auto document = take(EditableDocument::create(baseline, budget, {READ_BOUND}));

  CHECK(baseline->metadataCalls == 0);
  CHECK(baseline->readCalls == 0);
  CHECK(document->budget() == budget);
  CHECK(budget->usage().bytes > before.bytes);
  CHECK(budget->usage().pages == before.pages);
  CHECK(document->pinnedBudgetBytes(*budget) == budget->usage().bytes - before.bytes);

  const auto state = observe(*document);

  CHECK(state.version.resource.identity.instance != 0);
  CHECK(state.version.resource.identity.epoch != 0);
  CHECK(state.version.resource.lineage != 0);
  CHECK(state.version.revision != 0);
  CHECK(state.contentState != 0);
  CHECK_FALSE(state.byteExtent.has_value());
  CHECK(state.selection == EditableDocumentSelection{});
  CHECK_FALSE(state.canUndo);
  CHECK_FALSE(state.canRedo);
  CHECK_FALSE(state.dirty);
  CHECK_FALSE(state.sourceFailure.has_value());
  CHECK(baseline->readCalls == 0);
  CHECK(observe(*document).version == state.version);

  document.reset();

  CHECK(budget->usage().bytes == before.bytes);
}

TEST_CASE("editable provider can be created and observed on the same worker") {
  auto budget = take(SourceBudget::create());
  auto baseline = std::make_shared<Baseline>();
  auto result = worker([&] {
    auto document = take(EditableDocument::create(baseline, budget));

    return document->observe();
  });

  REQUIRE(result.has_value());
  CHECK(result->version.revision != 0);
  CHECK(baseline->metadataCalls > 0);
  CHECK(baseline->readCalls == 0);
}

TEST_CASE("editable read bridge visits an unknown extent above 4 GiB without scanning the prefix") {
  auto budget = take(SourceBudget::create());
  auto baseline = std::make_shared<Baseline>();
  auto document = take(EditableDocument::create(baseline, budget, {READ_BOUND}));
  auto source = take(ByteDocumentSource::create(document, budget, {READ_BOUND, 4096}));
  const auto info = inspect(*source);
  auto page = take(worker([&] {
    return source->read({info.revision, DISTANT_OFFSET, READ_BOUND, 9});
  }));

  CHECK(info.revision.dataRevision == observe(*document).version.revision);
  CHECK_FALSE(info.byteExtent.has_value());
  CHECK(baseline->readCalls == 1);
  CHECK(baseline->lastOffset == DISTANT_OFFSET);
  CHECK(baseline->lastDestination <= READ_BOUND);
  CHECK(page.offset() == DISTANT_OFFSET);
  CHECK(page.bytes().size() == READ_BOUND);
  CHECK(page.generation() == 9);
  CHECK_FALSE(page.finalEnd());
  CHECK_FALSE(observe(*document).byteExtent.has_value());
  CHECK(budget->usage().bytes < 128 * 1024);
}

TEST_CASE("editable read returns a bounded non-final short prefix without inventing extent") {
  auto budget = take(SourceBudget::create());
  auto baseline = std::make_shared<Baseline>();
  auto document = take(EditableDocument::create(baseline, budget, {READ_BOUND}));
  const auto state = observe(*document);
  std::array<std::byte, 100> destination{};

  baseline->shortRead = 3;

  const auto result = take(worker([&] {
    return document->read({state.version.revision, DISTANT_OFFSET}, destination, {});
  }));

  CHECK(result.bytesRead == 3);
  CHECK_FALSE(result.finalEnd);
  CHECK(baseline->lastDestination == READ_BOUND);
  CHECK_FALSE(observe(*document).byteExtent.has_value());
}

TEST_CASE("editable bridge accepts a positive non-final read at a known exact end") {
  auto budget = take(SourceBudget::create());
  auto baseline = std::make_shared<Baseline>();

  baseline->knownExtent = true;
  baseline->extent = 3;
  baseline->omitFinal = true;

  auto document = take(EditableDocument::create(baseline, budget));
  const auto state = observe(*document);
  std::array<std::byte, 3> destination{};
  const auto result = worker([&] {
    return document->read({state.version.revision, 0}, destination, {});
  });

  REQUIRE(result.has_value());
  CHECK(result->bytesRead == 3);
  CHECK(observe(*document).byteExtent == 3);

  const auto end = worker([&] {
    return document->read({state.version.revision, 3}, destination, {});
  });

  REQUIRE(end.has_value());
  CHECK(end->bytesRead == 0);
  CHECK(end->finalEnd);
}

TEST_CASE("editable owning byte pages survive source conflict and reverse owner release") {
  auto budget = take(SourceBudget::create());
  const auto initial = budget->usage().bytes;
  auto baseline = std::make_shared<Baseline>();
  auto document = take(EditableDocument::create(baseline, budget, {READ_BOUND}));
  auto source = take(ByteDocumentSource::create(document, budget, {READ_BOUND, 4096}));
  const auto info = inspect(*source);
  auto first = take(worker([&] {
    return source->read({info.revision, 0, READ_BOUND, 1});
  }));
  auto second = take(worker([&] {
    return source->read({info.revision, 100, READ_BOUND, 2});
  }));
  auto copy = first;

  ++baseline->revision;

  const auto conflict = observe(*document);

  CHECK(conflict.version.revision == info.revision.dataRevision);
  REQUIRE(conflict.sourceFailure.has_value());
  CHECK(conflict.sourceFailure->code == SourceError::REVISION_CHANGED);
  CHECK(refusal(worker([&] {
          return source->read({info.revision, 200, READ_BOUND, 3});
        }))
          .code == SourceError::REVISION_CHANGED);

  source.reset();
  document.reset();
  baseline.reset();

  CHECK(budget->usage().pages == 2);
  CHECK(std::ranges::all_of(first.bytes(), [](std::byte byte) {
    return byte == std::byte{'x'};
  }));
  CHECK(std::ranges::all_of(second.bytes(), [](std::byte byte) {
    return byte == std::byte{'x'};
  }));

  second = {};
  first = {};

  CHECK(budget->usage().pages == 1);
  CHECK(copy.bytes().size() == READ_BOUND);

  copy = {};

  CHECK(budget->usage().pages == 0);
  CHECK(budget->usage().bytes == initial);
}

TEST_CASE("editable observation retains authoritative local state alongside native source failure") {
  auto budget = take(SourceBudget::create());
  auto baseline = std::make_shared<Baseline>();
  auto document = take(EditableDocument::create(baseline, budget));
  const auto before = observe(*document);
  const DocumentError cause{SourceError::IO_ERROR, std::make_error_code(std::errc::permission_denied),
                            FileLogFailure{FileLogError::METADATA_FAILED, 5, FileLogOperation::METADATA}};

  baseline->metadataFailure = cause;

  const auto after = observe(*document);

  CHECK(after.version == before.version);
  CHECK(after.contentState == before.contentState);
  CHECK(after.selection == before.selection);
  CHECK(after.canUndo == before.canUndo);
  CHECK(after.canRedo == before.canRedo);
  CHECK(after.dirty == before.dirty);
  REQUIRE(after.sourceFailure.has_value());
  checkCause(*after.sourceFailure, cause);
  checkCause(refusal(worker([&] {
               return document->metadata({});
             })),
             cause);
}

TEST_CASE("editable document preserves typed read refusal and nested budget qualification") {
  auto budget = take(SourceBudget::create());
  auto baseline = std::make_shared<Baseline>();
  auto document = take(EditableDocument::create(baseline, budget));
  const auto state = observe(*document);
  std::array<std::byte, 8> destination{};
  DocumentError cause{SourceError::WOULD_BLOCK, std::make_error_code(std::errc::not_enough_memory), {}};

  cause.budgetDemand = SourceBudgetUsage{111, 1, 2, 3};
  cause.budgetPeak = SourceBudgetUsage{222, 2, 3, 4};
  baseline->readFailure = cause;

  const auto result = worker([&] {
    return document->read({state.version.revision, 0}, destination, {});
  });

  REQUIRE_FALSE(result.has_value());
  checkCause(result.error(), cause);
  REQUIRE(result.error().budgetDemand.has_value());
  REQUIRE(result.error().budgetPeak.has_value());
  CHECK(result.error().budgetDemand->bytes == cause.budgetDemand->bytes);
  CHECK(result.error().budgetDemand->work == cause.budgetDemand->work);
  CHECK(result.error().budgetPeak->bytes == cause.budgetPeak->bytes);
  CHECK(result.error().budgetPeak->pages == cause.budgetPeak->pages);
  CHECK(result.error().budgetPeak->work == cause.budgetPeak->work);
  CHECK(result.error().budgetPeak->consumers == cause.budgetPeak->consumers);
}

TEST_CASE("editable document validates read results cancellation overflow and callback failures") {
  auto budget = take(SourceBudget::create());
  auto baseline = std::make_shared<Baseline>();
  auto document = take(EditableDocument::create(baseline, budget, {READ_BOUND}));
  const auto state = observe(*document);
  std::array<std::byte, 8> destination{};
  SourceError expected = SourceError::INVALID_REPLY;
  std::stop_source stop;
  std::uint64_t offset{};

  SUBCASE("oversized initialized prefix") {
    baseline->oversized = true;
  }
  SUBCASE("empty non-final reply") {
    baseline->empty = true;
    expected = SourceError::NO_PROGRESS;
  }
  SUBCASE("inconsistent definitive EOF against captured exact extent") {
    baseline->knownExtent = true;
    baseline->forceFinal = true;
    // Capture the exact extent before exercising the inconsistent reply.
    (void)observe(*document);
  }
  SUBCASE("source changes during one read") {
    baseline->changeDuringRead = true;
    expected = SourceError::REVISION_CHANGED;
  }
  SUBCASE("late cancellation") {
    baseline->cancelDuringRead = &stop;
    expected = SourceError::CANCELLED;
  }
  SUBCASE("early cancellation") {
    stop.request_stop();
    expected = SourceError::CANCELLED;
  }
  SUBCASE("uint64 range overflow") {
    offset = std::numeric_limits<std::uint64_t>::max() - 3;
    expected = SourceError::POSITION_EXHAUSTED;
  }
  SUBCASE("allocation exception") {
    baseline->throwAllocation = true;
    expected = SourceError::NO_MEMORY;
  }
  SUBCASE("provider exception") {
    baseline->throwCallback = true;
    expected = SourceError::CALLBACK_FAILED;
  }

  const auto result = worker([&] {
    return document->read({state.version.revision, offset}, destination, stop.get_token());
  });

  REQUIRE_FALSE(result.has_value());
  CHECK(result.error().code == expected);
}

TEST_CASE("editable document keeps forward-only baseline capability and revisit refusal") {
  auto budget = take(SourceBudget::create());
  auto baseline = std::make_shared<Baseline>();

  baseline->seekable = false;

  auto document = take(EditableDocument::create(baseline, budget));
  const auto state = observe(*document);
  std::array<std::byte, 8> destination{};

  CHECK_FALSE(document->capabilities().seekable);
  CHECK_FALSE(document->capabilities().immutable);
  CHECK_FALSE(document->capabilities().readSessions);
  CHECK(take(worker([&] {
          return document->read({state.version.revision, 0}, destination, {});
        }))
          .bytesRead == 8);
  CHECK(refusal(worker([&] {
          return document->read({state.version.revision, 0}, destination, {});
        }))
          .code == SourceError::UNSUPPORTED);
}

TEST_CASE("independent editable view sources serialize the same baseline provider") {
  auto budget = take(SourceBudget::create());
  auto baseline = std::make_shared<Baseline>();
  auto document = take(EditableDocument::create(baseline, budget, {READ_BOUND}));
  auto left = take(ByteDocumentSource::create(document, budget, {READ_BOUND, 4096}));
  auto right = take(ByteDocumentSource::create(document, budget, {READ_BOUND, 4096}));
  const auto a = inspect(*left);
  const auto b = inspect(*right);
  std::atomic<unsigned> ready{};
  auto readMany = [&](ByteDocumentSource &source, DocumentRevision revision) {
    ++ready;

    while (ready.load() != 2) {
      std::this_thread::yield();
    }

    for (std::uint64_t n = 0; n < 64; ++n) {
      auto page = source.read({revision, n * READ_BOUND, READ_BOUND, n});

      if (!page || page->bytes().size() != READ_BOUND) {
        return false;
      }
    }

    return true;
  };
  auto first = std::async(std::launch::async, [&] {
    return readMany(*left, a.revision);
  });
  auto second = std::async(std::launch::async, [&] {
    return readMany(*right, b.revision);
  });

  CHECK(first.get());
  CHECK(second.get());
  CHECK_FALSE(baseline->overlapping.load());
  CHECK(budget->usage().work == 0);
  CHECK(budget->usage().pages == 0);
}

TEST_CASE("editable source releases optional baseline cache through the ordinary source hook") {
  auto budget = take(SourceBudget::create());
  auto baseline = std::make_shared<Baseline>();
  auto document = take(EditableDocument::create(baseline, budget));
  auto source = take(ByteDocumentSource::create(document, budget));
  constexpr std::size_t CACHE_BYTES = 4096;

  baseline->optionalCache.emplace(take(budget->reserve({CACHE_BYTES, 0, 0, 0})));

  const auto held = budget->usage().bytes;
  const auto pinned = document->pinnedBudgetBytes(*budget);

  CHECK(source->tryReleaseOptionalStorage());
  CHECK(budget->usage().bytes == held - CACHE_BYTES);
  CHECK(document->pinnedBudgetBytes(*budget) == pinned);
  CHECK_FALSE(source->tryReleaseOptionalStorage());
  CHECK(baseline->metadataCalls == 0);
  CHECK(baseline->readCalls == 0);
}

TEST_CASE("editable cold admission reports the exact rejected model credit without baseline I/O") {
  SourceBudgetOptions limits;

  limits.maxBytes = SourceBudget::ROOT_METADATA_BYTES + 1;

  auto budget = take(SourceBudget::create(limits));
  auto baseline = std::make_shared<Baseline>();
  const auto before = budget->usage();
  auto result = EditableDocument::create(baseline, budget);

  REQUIRE_FALSE(result.has_value());
  CHECK(result.error().code == SourceError::WOULD_BLOCK);
  REQUIRE(result.error().budgetDemand.has_value());
  CHECK(result.error().budgetDemand->bytes > 1);
  CHECK(baseline->metadataCalls == 0);
  CHECK(baseline->readCalls == 0);
  CHECK(budget->usage().bytes == before.bytes);
}

TEST_CASE("editable document rejects invalid cold arguments") {
  auto budget = take(SourceBudget::create());
  auto baseline = std::make_shared<Baseline>();

  CHECK(refusal(EditableDocument::create({}, budget)).code == SourceError::INVALID_ARGUMENT);
  CHECK(refusal(EditableDocument::create(baseline, {})).code == SourceError::INVALID_ARGUMENT);
  CHECK(refusal(EditableDocument::create(baseline, budget, {0})).code == SourceError::INVALID_ARGUMENT);
  CHECK(baseline->metadataCalls == 0);
  CHECK(baseline->readCalls == 0);
}
