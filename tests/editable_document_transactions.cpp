// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>
#include <portals/editable_document.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <future>
#include <limits>
#include <new>
#include <random>
#include <string>
#include <type_traits>
#include <utility>

namespace allocationTest {
thread_local std::ptrdiff_t remaining{-1};

// GCC otherwise inlines the malloc-backed replacement delete and diagnoses a
// false allocation/deallocation mismatch at ordinary new expressions.
#if defined(__GNUC__)
[[gnu::noinline]]
#endif
void release(void *value) noexcept {
  std::free(value);
}
} // namespace allocationTest

void *operator new(std::size_t size) {
  if (allocationTest::remaining == 0) {
    throw std::bad_alloc();
  }

  if (allocationTest::remaining > 0) {
    --allocationTest::remaining;
  }

  if (auto *value = std::malloc(size == 0 ? 1 : size)) {
    return value;
  }

  throw std::bad_alloc();
}

void *operator new[](std::size_t size) {
  return ::operator new(size);
}

void operator delete(void *value) noexcept {
  allocationTest::release(value);
}

void operator delete(void *value, std::size_t) noexcept {
  ::operator delete(value);
}

void operator delete[](void *value) noexcept {
  ::operator delete(value);
}

void operator delete[](void *value, std::size_t) noexcept {
  ::operator delete(value);
}

void *operator new(std::size_t size, const std::nothrow_t &) noexcept {
  try {
    return ::operator new(size);
  } catch (...) {
    return nullptr;
  }
}

void *operator new[](std::size_t size, const std::nothrow_t &tag) noexcept {
  return ::operator new(size, tag);
}

void operator delete(void *value, const std::nothrow_t &) noexcept {
  ::operator delete(value);
}

void operator delete[](void *value, const std::nothrow_t &) noexcept {
  ::operator delete(value);
}

namespace {
using namespace portals;
constexpr std::size_t STEP_BYTES = 7;
constexpr std::size_t MAX_PROOF_STEPS = 4096;
constexpr auto DISTANT = (std::uint64_t{1} << 32) + 71;

static_assert(std::is_nothrow_move_constructible_v<PreparedDocumentEdit>);
static_assert(std::is_nothrow_move_assignable_v<PreparedDocumentEdit>);
static_assert(!std::is_copy_constructible_v<PreparedDocumentEdit>);
static_assert(noexcept(std::declval<EditableDocument &>().commitEdit(std::declval<PreparedDocumentEdit &&>())));

template <class T, class E> T take(std::expected<T, E> value) {
  if (!value) {
    if constexpr (std::is_same_v<E, EditableDocumentError>) {
      INFO("document code=", static_cast<int>(value.error().code));

      if (value.error().source) {
        INFO("source code=", static_cast<int>(value.error().source->code));
        REQUIRE(value.has_value());
      } else {
        REQUIRE(value.has_value());
      }
    } else if constexpr (requires { value.error().code; }) {
      INFO("source code=", static_cast<int>(value.error().code));
      REQUIRE(value.has_value());
    } else if constexpr (std::is_enum_v<E>) {
      INFO("typed code=", static_cast<int>(value.error()));
      REQUIRE(value.has_value());
    } else {
      REQUIRE(value.has_value());
    }
  }

  return std::move(*value);
}

template <class T, class E> E refusal(std::expected<T, E> value) {
  REQUIRE_FALSE(value.has_value());

  return value.error();
}

template <class F> auto worker(F &&function) {
  return std::async(std::launch::async, std::forward<F>(function)).get();
}

class MutableBytes final : public ByteDocumentProvider {
public:
  explicit MutableBytes(std::string value) : bytes(std::move(value)) {
  }

  std::string bytes;
  std::uint64_t revision{1};
  std::size_t calls{};
  std::size_t requested{};
  bool failRead{};
  std::shared_ptr<SourceBudget> workspaceBudget;
  std::size_t workspaceDemand{};
  std::size_t metadataCalls{};
  std::optional<std::size_t> failReadAt;
  std::optional<std::size_t> failMetadataAt;
  bool dynamicWorkspace{};
  SourceBudgetUsage failedUsage;
  std::optional<SourceBudgetUsage> failedDemand;

  std::expected<SourceCredit, DocumentError> reserveWorkspace(bool metadata) {
    const bool selected = metadata ? failMetadataAt == metadataCalls : (!failReadAt || failReadAt == calls);

    if (!workspaceBudget || !selected) {
      return SourceCredit{};
    }

    const auto usage = workspaceBudget->usage();
    const SourceBudgetUsage demand{dynamicWorkspace ? workspaceBudget->options().maxBytes - usage.bytes + 1
                                                    : workspaceDemand,
                                   0, dynamicWorkspace ? 1u : 0u, 0};
    auto admitted = workspaceBudget->reserve(demand);

    if (!admitted) {
      DocumentError error{admitted.error(), {}, {}};

      failedUsage = usage;
      failedDemand = demand;
      error.budgetDemand = demand;
      error.budgetPeak = demand;

      return std::unexpected(error);
    }

    return std::move(*admitted);
  }

  ByteDocumentCapabilities capabilities() const noexcept override {
    return {true, false, false};
  }

  std::expected<ByteDocumentMetadata, DocumentError> metadata(std::stop_token) override {
    ++metadataCalls;

    auto workspace = reserveWorkspace(true);

    if (!workspace) {
      return std::unexpected(workspace.error());
    }

    return ByteDocumentMetadata{revision, bytes.size()};
  }

  std::expected<ByteReadResult, DocumentError> read(const ByteReadCommand &command, std::span<std::byte> destination,
                                                    std::stop_token) override {
    ++calls;
    requested += destination.size();

    if (failRead) {
      throw std::bad_alloc();
    }

    auto workspace = reserveWorkspace(false);

    if (!workspace) {
      return std::unexpected(workspace.error());
    }

    if (command.dataRevision != revision) {
      return std::unexpected(DocumentError{SourceError::REVISION_CHANGED, {}, {}});
    }

    if (command.offset > bytes.size()) {
      return std::unexpected(DocumentError{SourceError::INVALID_ARGUMENT, {}, {}});
    }

    const auto offset = static_cast<std::size_t>(command.offset);
    const auto count = std::min(destination.size(), bytes.size() - offset);

    std::memcpy(destination.data(), bytes.data() + offset, count);

    return ByteReadResult{count, offset + count == bytes.size()};
  }
};

class SparseLines final : public ByteDocumentProvider {
public:
  std::size_t calls{};
  std::size_t requested{};
  std::optional<std::uint64_t> extent;
  std::optional<std::uint64_t> discoveryExtent;
  bool retainDiscoveredExtent{true};
  std::uint64_t lowest{std::numeric_limits<std::uint64_t>::max()};
  std::uint64_t lastOffset{};

  ByteDocumentCapabilities capabilities() const noexcept override {
    return {true, true, false};
  }

  std::expected<ByteDocumentMetadata, DocumentError> metadata(std::stop_token) override {
    return ByteDocumentMetadata{1, extent};
  }

  std::expected<ByteDocumentMetadata, DocumentError> discoverExtent(std::stop_token) override {
    const auto discovered = discoveryExtent ? discoveryExtent : extent;

    if (retainDiscoveredExtent) {
      extent = discovered;
    }

    return ByteDocumentMetadata{1, discovered};
  }

  std::expected<ByteReadResult, DocumentError> read(const ByteReadCommand &command, std::span<std::byte> destination,
                                                    std::stop_token) override {
    lastOffset = command.offset;
    ++calls;
    requested += destination.size();
    lowest = std::min(lowest, command.offset);

    for (std::size_t i = 0; i < destination.size(); ++i) {
      destination[i] = (command.offset + i) % STEP_BYTES == 0 ? std::byte{'\n'} : std::byte{'x'};
    }

    return ByteReadResult{destination.size(), false};
  }
};

struct Fixture {
  std::shared_ptr<SourceBudget> budget;
  std::shared_ptr<MutableBytes> baseline;
  std::shared_ptr<EditableDocument> document;

  explicit Fixture(std::string text, EditableDocumentOptions options = {}, SourceBudgetOptions budgetOptions = {})
      : budget(take(SourceBudget::create(budgetOptions))), baseline(std::make_shared<MutableBytes>(std::move(text))),
        document(take(EditableDocument::create(baseline, budget, options))) {
  }
};

EditableDocumentObservation observe(EditableDocument &document) {
  return take(document.observe());
}

PreparedDocumentEdit prepare(EditableDocument &document, std::span<const EditableTextReplacement> changes,
                             EditableDocumentSelection selection,
                             TextHistoryKind kind = TextHistoryKind::PROGRAMMATIC) {
  const auto current = observe(document);

  return take(document.beginEdit(current.version, changes, selection, kind, {STEP_BYTES, 1024}));
}

std::expected<void, EditableDocumentError> finish(EditableDocument &document, PreparedDocumentEdit &prepared) {
  for (std::size_t step = 0; step < MAX_PROOF_STEPS; ++step) {
    auto progress = document.advanceEdit(prepared);

    if (!progress) {
      return std::unexpected(progress.error());
    }

    CHECK(progress->bytesRead <= STEP_BYTES);
    CHECK(progress->bytesProcessed <= STEP_BYTES);

    if (progress->state == EditableDocumentPreparationState::READY) {
      CHECK(prepared.state() == EditableDocumentPreparationState::READY);

      return {};
    }
  }

  FAIL("Preparation did not finish within the finite fixture watchdog");

  return std::unexpected(EditableDocumentError{});
}

EditableDocumentReceipt publish(EditableDocument &document, PreparedDocumentEdit &prepared) {
  REQUIRE(finish(document, prepared).has_value());

  return take(document.commitEdit(std::move(prepared)));
}

EditableDocumentReceipt replace(EditableDocument &document, std::uint64_t first, std::uint64_t last,
                                std::string_view text, EditableDocumentSelection selection,
                                TextHistoryKind kind = TextHistoryKind::PROGRAMMATIC) {
  const std::array changes{EditableTextReplacement{first, last, text}};
  auto prepared = prepare(document, changes, selection, kind);

  return publish(document, prepared);
}

EditableDocumentReceipt traverse(EditableDocument &document, bool undo) {
  const auto version = observe(document).version;
  auto prepared =
    take(undo ? document.beginUndo(version, {STEP_BYTES, 1024}) : document.beginRedo(version, {STEP_BYTES, 1024}));

  return publish(document, prepared);
}

std::string readAt(EditableDocument &document, std::uint64_t first, std::size_t size) {
  const auto version = observe(document).version;
  std::string result(size, '\0');
  std::size_t done{};

  while (done < size) {
    auto output = std::as_writable_bytes(std::span(result)).subspan(done);
    const auto read = take(document.read({version.revision, first + done}, output, {}));

    REQUIRE(read.bytesRead > 0);
    REQUIRE(read.bytesRead <= output.size());

    done += read.bytesRead;
  }

  return result;
}

std::string readAll(EditableDocument &document) {
  const auto current = observe(document);

  REQUIRE(current.byteExtent.has_value());

  return readAt(document, 0, static_cast<std::size_t>(*current.byteExtent));
}

void sameState(const EditableDocumentObservation &actual, const EditableDocumentObservation &expected) {
  CHECK(actual.version == expected.version);
  CHECK(actual.contentState == expected.contentState);
  CHECK(actual.byteExtent == expected.byteExtent);
  CHECK(actual.selection == expected.selection);
  CHECK(actual.canUndo == expected.canUndo);
  CHECK(actual.canRedo == expected.canRedo);
  CHECK(actual.dirty == expected.dirty);
}

ModelBookmark bookmark(EditableDocument &document, std::uint64_t offset, PositionAffinity affinity) {
  const auto version = observe(document).version;

  return take(ModelBookmark::create(version.resource, {PositionKind::TEXT, {}, offset, version.revision, affinity}));
}

PositionReply resolveRequest(EditableDocument &document, const PositionRequest &request) {
  for (std::size_t step = 0; step < MAX_PROOF_STEPS; ++step) {
    const auto reply = take(document.resolve(request));

    REQUIRE(positionReplyMatches(request, reply));

    if (reply.state != PositionResolution::PENDING) {
      return reply;
    }
  }

  FAIL("Position resolution exceeded the finite fixture watchdog");

  return {};
}

PositionReply resolve(EditableDocument &document, const ModelBookmark &mark) {
  const auto current = observe(document);
  const auto delivery = take(ModelResource::create()).identity;
  const PositionRequest request{delivery, current.version.revision, 1, mark};

  return resolveRequest(document, request);
}

void checkOwnedBudgetPeak(const EditableDocumentError &error, const MutableBytes &provider,
                          SourceBudgetUsage beforeOperation) {
  REQUIRE(error.source.has_value());
  CHECK(error.source->code == SourceError::WOULD_BLOCK);
  REQUIRE(error.source->budgetDemand.has_value());
  REQUIRE(error.source->budgetPeak.has_value());
  REQUIRE(provider.failedDemand.has_value());

  const auto demand = *provider.failedDemand;
  const auto ownedBytes = provider.failedUsage.bytes - beforeOperation.bytes;
  const auto ownedWork = provider.failedUsage.work - beforeOperation.work;

  CAPTURE(ownedBytes);
  CAPTURE(ownedWork);
  CAPTURE(demand.bytes);
  CAPTURE(provider.calls);
  CAPTURE(provider.metadataCalls);
  CHECK(error.source->budgetDemand->bytes == demand.bytes);
  CHECK(error.source->budgetDemand->work == demand.work);
  CHECK(error.source->budgetPeak->bytes == demand.bytes + ownedBytes);
  CHECK(error.source->budgetPeak->work == demand.work + ownedWork);
}

} // namespace

TEST_CASE("transactions publish two disjoint replacements in one revision and own deferred input") {
  worker([] {
    Fixture fixture("0123456789");
    const auto before = observe(*fixture.document);
    std::string inserted("AB");
    std::array changes{EditableTextReplacement{7, 9, "Z"}, EditableTextReplacement{1, 3, inserted}};
    auto prepared = prepare(*fixture.document, changes, {3, 3});

    CHECK(prepared.baseVersion() == before.version);
    inserted.assign("qq");
    changes.fill({0, 0, "wrong"});
    sameState(observe(*fixture.document), before);

    const auto receipt = publish(*fixture.document, prepared);

    CHECK(receipt.changed);
    CHECK(receipt.version.resource == before.version.resource);
    CHECK(receipt.version.revision == before.version.revision + 1);
    CHECK(receipt.contentState != before.contentState);
    CHECK(receipt.selection == EditableDocumentSelection{3, 3});
    CHECK(prepared.state() == EditableDocumentPreparationState::EMPTY);
    CHECK(readAll(*fixture.document) == "0AB3456Z9");
    CHECK(fixture.baseline->bytes == "0123456789");
  });
}

TEST_CASE("transactions reject overlapping ranges duplicate insertions and one invalid UTF8 member atomically") {
  worker([] {
    for (unsigned scenario = 0; scenario < 3; ++scenario) {
      Fixture fixture("abcdef");
      const auto before = observe(*fixture.document);
      std::array changes{EditableTextReplacement{1, 4, "x"}, EditableTextReplacement{3, 5, "y"}};

      if (scenario == 1) {
        changes = {EditableTextReplacement{2, 2, "x"}, EditableTextReplacement{2, 2, "y"}};
      } else if (scenario == 2) {
        changes = {EditableTextReplacement{1, 2, "x"}, EditableTextReplacement{4, 5, "\xff"}};
      }

      auto begun =
        fixture.document->beginEdit(before.version, changes, {0, 0}, TextHistoryKind::PROGRAMMATIC, {STEP_BYTES, 1024});
      std::optional<EditableDocumentError> error;

      if (begun) {
        auto completed = finish(*fixture.document, *begun);

        REQUIRE_FALSE(completed.has_value());
        error = completed.error();
      } else {
        error = begun.error();
      }

      REQUIRE_FALSE(error->source.has_value());
      CHECK(error->code == (scenario == 2 ? TextDocumentError::INVALID_TEXT : TextDocumentError::INVALID_ARGUMENT));
      sameState(observe(*fixture.document), before);
      CHECK(readAll(*fixture.document) == "abcdef");
    }
  });
}

TEST_CASE("transactions prove grapheme edges and final RI Extend and ZWJ joins") {
  worker([] {
    const std::array baselines{std::string("aZ"), std::string("\xf0\x9f\x87\xa6|\xf0\x9f\x87\xa7"),
                               std::string("\xf0\x9f\x91\xa9|\xf0\x9f\x92\xbb")};
    const std::array insertions{std::string("\xcc\x81"), std::string(), std::string("\xe2\x80\x8d")};
    const std::array<std::uint64_t, 3> starts{1, 4, 4};
    const std::array<std::uint64_t, 3> ends{1, 5, 5};

    for (std::size_t i = 0; i < baselines.size(); ++i) {
      Fixture fixture(baselines[i]);
      auto expected = baselines[i];

      expected.replace(static_cast<std::size_t>(starts[i]), static_cast<std::size_t>(ends[i] - starts[i]),
                       insertions[i]);
      REQUIRE(GraphemeText::from(expected).has_value());
      replace(*fixture.document, starts[i], ends[i], insertions[i], {expected.size(), expected.size()});
      CHECK(readAll(*fixture.document) == expected);

      const auto before = observe(*fixture.document);
      const std::array bad{EditableTextReplacement{1, 1, "x"}};
      auto begun =
        fixture.document->beginEdit(before.version, bad, {0, 0}, TextHistoryKind::PROGRAMMATIC, {STEP_BYTES, 1024});

      if (begun) {
        const auto error = refusal(finish(*fixture.document, *begun));

        CHECK(error.code == TextDocumentError::NOT_BOUNDARY);
      } else {
        CHECK(begun.error().code == TextDocumentError::NOT_BOUNDARY);
      }

      sameState(observe(*fixture.document), before);
    }
  });
}

TEST_CASE("transactions qualify competing commits foreign owners and grouping generation") {
  worker([] {
    Fixture fixture("abcdef");
    Fixture foreign("abcdef");
    const std::array changes{EditableTextReplacement{1, 2, "X"}};
    auto winner = prepare(*fixture.document, changes, {2, 2});
    auto loser = prepare(*fixture.document, changes, {2, 2});

    REQUIRE(finish(*fixture.document, winner).has_value());
    REQUIRE(finish(*fixture.document, loser).has_value());
    CHECK(refusal(foreign.document->commitEdit(std::move(winner))).code == TextDocumentError::STALE);
    REQUIRE(winner.state() == EditableDocumentPreparationState::READY);
    take(fixture.document->commitEdit(std::move(winner)));

    const auto accepted = observe(*fixture.document);

    CHECK(refusal(fixture.document->commitEdit(std::move(loser))).code == TextDocumentError::STALE);
    sameState(observe(*fixture.document), accepted);

    auto stopped = prepare(*fixture.document, changes, {2, 2});

    REQUIRE(finish(*fixture.document, stopped).has_value());
    fixture.document->stopGrouping();
    CHECK(refusal(fixture.document->commitEdit(std::move(stopped))).code == TextDocumentError::STALE);
    sameState(observe(*fixture.document), accepted);
  });
}

TEST_CASE("transactions preserve redo and content state for touched-byte no-op selection changes") {
  worker([] {
    Fixture fixture("abc");

    replace(*fixture.document, 1, 2, "X", {2, 2});
    traverse(*fixture.document, true);

    const auto before = observe(*fixture.document);

    REQUIRE(before.canRedo);

    const auto receipt = replace(*fixture.document, 0, 1, "a", {1, 1});
    const auto after = observe(*fixture.document);

    CHECK_FALSE(receipt.changed);
    CHECK(after.version == before.version);
    CHECK(after.contentState == before.contentState);
    CHECK(after.canRedo);
    CHECK(after.selection == EditableDocumentSelection{1, 1});
    traverse(*fixture.document, false);
    CHECK(readAll(*fixture.document) == "aXc");
  });
}

TEST_CASE("transactions match finite branching under default logical retention") {
  worker([] {
    Fixture fixture("seed", {}, {8 * 1024 * 1024});
    auto oracle = take(FiniteTextDocument::create("seed"));
    std::mt19937 random(0x323);

    for (std::size_t step = 0; step < 80; ++step) {
      const auto action = random() % 5;

      if (action == 0 && oracle->canUndo()) {
        REQUIRE(oracle->undo().has_value());
        traverse(*fixture.document, true);
      } else if (action == 1 && oracle->canRedo()) {
        REQUIRE(oracle->redo().has_value());
        traverse(*fixture.document, false);
      } else {
        const auto length = oracle->text().bytes().size();
        const auto first = static_cast<std::size_t>(random()) % (length + 1);
        const auto erased = first < length && random() % 2 ? 1u : 0u;
        const std::string inserted(1, static_cast<char>('a' + random() % 26));

        REQUIRE(oracle->replace(first, first + erased, inserted).has_value());
        replace(*fixture.document, first, first + erased, inserted, {first + 1, first + 1});
      }

      const auto current = observe(*fixture.document);

      CHECK(readAll(*fixture.document) == oracle->text().bytes());
      CAPTURE(step);
      CAPTURE(fixture.budget->usage().bytes);
      CAPTURE(fixture.document->pinnedBudgetBytes(*fixture.budget));
      CHECK(current.canUndo == oracle->canUndo());
      CHECK(current.canRedo == oracle->canRedo());
      CHECK(current.selection.cursor == oracle->selection().cursor);
      CHECK(current.selection.anchor == oracle->selection().anchor);
      CHECK(current.dirty == oracle->dirty());
    }
  });
}

TEST_CASE("transactions group adjacent typing and keep branch content tokens distinct") {
  worker([] {
    Fixture fixture("");

    replace(*fixture.document, 0, 0, "a", {1, 1}, TextHistoryKind::TYPING);
    replace(*fixture.document, 1, 1, "b", {2, 2}, TextHistoryKind::TYPING);

    const auto abandoned = observe(*fixture.document).contentState;

    traverse(*fixture.document, true);
    CHECK(readAll(*fixture.document).empty());
    replace(*fixture.document, 0, 0, "z", {1, 1}, TextHistoryKind::TYPING);
    CHECK_FALSE(observe(*fixture.document).canRedo);
    CHECK(observe(*fixture.document).contentState != abandoned);
  });
}

TEST_CASE("transactions reject fixed-root admission without evicting current history or savepoint") {
  worker([] {
    Fixture fixture("abc");

    replace(*fixture.document, 0, 1, "X", {1, 1});

    const auto ticket = take(fixture.document->beginSave("first.txt"));

    REQUIRE(fixture.document->acknowledgeSave(ticket).has_value());

    const auto before = observe(*fixture.document);
    const auto remaining = fixture.budget->options().maxBytes - fixture.budget->usage().bytes;
    auto occupied = take(fixture.budget->reserve({remaining, 0, 0, 0}));
    const std::array changes{EditableTextReplacement{1, 2, "longer"}};
    const auto error = refusal(fixture.document->beginEdit(before.version, changes, {0, 0}));

    REQUIRE(error.source.has_value());
    CHECK(error.source->code == SourceError::WOULD_BLOCK);
    sameState(observe(*fixture.document), before);
    CHECK(fixture.document->savepoint().target() == "first.txt");
    occupied = {};
    traverse(*fixture.document, true);
    CHECK(readAll(*fixture.document) == "abc");
  });
}

TEST_CASE("transactions retain old owning pages through branch discard and model destruction") {
  Fixture fixture("abcdef");
  auto source = take(ByteDocumentSource::create(fixture.document, fixture.budget, {STEP_BYTES, 4096}));

  worker([&] {
    const auto info = take(source->inspect());
    auto page = take(source->read({info.revision, 0, 6, 1}));

    replace(*fixture.document, 0, 6, "new", {3, 3});
    traverse(*fixture.document, true);
    replace(*fixture.document, 0, 6, "branch", {6, 6});
    source.reset();
    fixture.document.reset();
    fixture.baseline.reset();

    CHECK(std::string(reinterpret_cast<const char *>(page.bytes().data()), page.bytes().size()) == "abcdef");
    CHECK(fixture.budget->usage().pages == 1);

    const auto pinned = fixture.budget->usage().bytes;

    page = {};
    CHECK(fixture.budget->usage().pages == 0);
    CHECK(fixture.budget->usage().bytes < pinned);
    CHECK(fixture.budget->usage().bytes == SourceBudget::ROOT_METADATA_BYTES);
  });
}

TEST_CASE("transactions edit unknown-total ranges above 4 GiB using only local source context") {
  worker([] {
    auto budget = take(SourceBudget::create());
    auto baseline = std::make_shared<SparseLines>();
    auto document = take(EditableDocument::create(baseline, budget, {STEP_BYTES}));
    const auto before = observe(*document);

    REQUIRE_FALSE(before.byteExtent.has_value());
    replace(*document, DISTANT, DISTANT + 1, "Q", {DISTANT + 1, DISTANT + 1});
    CHECK(readAt(*document, DISTANT, 1) == "Q");
    CHECK_FALSE(observe(*document).byteExtent.has_value());
    CHECK(baseline->lowest > DISTANT - 4 * STEP_BYTES);
    CHECK(baseline->requested < 128 * STEP_BYTES);
  });
}

TEST_CASE("transactions map separate and adjacent splices through Undo Redo and unchanged gaps") {
  worker([] {
    Fixture fixture("abcdefghij");
    const auto gap = bookmark(*fixture.document, 5, PositionAffinity::FORWARD);
    const auto deleted = bookmark(*fixture.document, 1, PositionAffinity::BACKWARD);
    const std::array changes{EditableTextReplacement{1, 3, "X"}, EditableTextReplacement{7, 9, "YZ!"}};
    auto prepared = prepare(*fixture.document, changes, {0, 0});

    publish(*fixture.document, prepared);

    const auto mapped = resolve(*fixture.document, gap);

    CHECK(mapped.state == PositionResolution::EXACT);
    CHECK(mapped.position.offset == 4);
    CHECK(resolve(*fixture.document, deleted).position.offset == 1);
    traverse(*fixture.document, true);
    CHECK(resolve(*fixture.document, gap).position.offset == 5);
    traverse(*fixture.document, false);
    CHECK(resolve(*fixture.document, gap).position.offset == 4);

    const auto adjacent = bookmark(*fixture.document, 4, PositionAffinity::FORWARD);
    const std::array neighbours{EditableTextReplacement{2, 4, "A"}, EditableTextReplacement{4, 6, "BC"}};
    auto next = prepare(*fixture.document, neighbours, {0, 0});

    publish(*fixture.document, next);
    CHECK(readAll(*fixture.document) == "aXABCYZ!j");
    CHECK(resolve(*fixture.document, adjacent).position.offset == 5);
  });
}

TEST_CASE("transactions reject overflowing ranges without source access or publication") {
  worker([] {
    Fixture fixture("abc");
    const auto before = observe(*fixture.document);
    const auto calls = fixture.baseline->calls;
    const std::array changes{EditableTextReplacement{std::numeric_limits<std::uint64_t>::max(), 0, "x"}};
    const auto error = refusal(fixture.document->beginEdit(before.version, changes, {0, 0}));

    CHECK_FALSE(error.source.has_value());
    CHECK(error.code == TextDocumentError::INVALID_ARGUMENT);
    CHECK(fixture.baseline->calls == calls);
    sameState(observe(*fixture.document), before);
  });
}

TEST_CASE("transactions distinguish preaccept provider conflict from a later accepted local edit") {
  worker([] {
    Fixture fixture("abcdef");
    const std::array changes{EditableTextReplacement{1, 2, "X"}};
    auto prepared = prepare(*fixture.document, changes, {2, 2});

    REQUIRE(finish(*fixture.document, prepared).has_value());
    ++fixture.baseline->revision;

    const auto error = refusal(fixture.document->commitEdit(std::move(prepared)));

    REQUIRE(error.source.has_value());
    CHECK(error.source->code == SourceError::REVISION_CHANGED);
    CHECK(observe(*fixture.document).version.revision == 1);
    CHECK_FALSE(observe(*fixture.document).canUndo);

    Fixture accepted("abcdef");
    const auto receipt = replace(*accepted.document, 1, 2, "X", {2, 2});

    ++accepted.baseline->revision;

    const auto after = observe(*accepted.document);

    REQUIRE(after.sourceFailure.has_value());
    CHECK(after.version == receipt.version);
    CHECK(after.contentState == receipt.contentState);
    CHECK(after.canUndo);
  });
}

TEST_CASE("transactions save acknowledgements follow content state and ordered owning target metadata") {
  worker([] {
    Fixture fixture("abc");
    std::string target("base.txt");
    const auto old = take(fixture.document->beginSave(target));

    target.assign("changed");
    replace(*fixture.document, 0, 1, "X", {1, 1});

    const auto edited = observe(*fixture.document);
    const auto newer = take(fixture.document->beginSave("new.txt"));

    REQUIRE(fixture.document->acknowledgeSave(old).has_value());
    CHECK(old.target() == "base.txt");
    CHECK(fixture.document->savepoint().target() == "base.txt");
    CHECK(observe(*fixture.document).dirty);
    traverse(*fixture.document, true);
    CHECK_FALSE(observe(*fixture.document).dirty);
    traverse(*fixture.document, false);
    REQUIRE(fixture.document->acknowledgeSave(newer).has_value());
    CHECK_FALSE(observe(*fixture.document).dirty);
    CHECK(refusal(fixture.document->acknowledgeSave(old)).code == TextDocumentError::STALE);
    CHECK(fixture.document->savepoint().target() == "new.txt");
    CHECK(observe(*fixture.document).version.resource == edited.version.resource);
    CHECK(observe(*fixture.document).canUndo);
  });
}

TEST_CASE("transactions abandon and cancel only their own prepared storage") {
  worker([] {
    Fixture fixture("abcdef");
    const auto before = observe(*fixture.document);
    const auto bytes = fixture.budget->usage().bytes;
    const std::array changes{EditableTextReplacement{1, 2, "XYZ"}};

    {
      auto abandoned = prepare(*fixture.document, changes, {4, 4});

      CHECK(fixture.budget->usage().bytes > bytes);
      sameState(observe(*fixture.document), before);
    }

    CHECK(fixture.budget->usage().bytes == bytes);

    auto cancelled = prepare(*fixture.document, changes, {4, 4});
    std::stop_source stop;

    stop.request_stop();

    const auto error = refusal(fixture.document->advanceEdit(cancelled, stop.get_token()));

    REQUIRE(error.source.has_value());
    CHECK(error.source->code == SourceError::CANCELLED);
    CHECK(fixture.budget->usage().bytes > bytes);
    sameState(observe(*fixture.document), before);
    cancelled = {};
    CHECK(fixture.budget->usage().bytes == bytes);
  });
}

TEST_CASE("transactions expose a terminal proof failure without promising pending work") {
  worker([] {
    Fixture fixture("\xf0\x9f\x87\xa6|\xf0\x9f\x87\xa7");
    const auto before = observe(*fixture.document);
    const std::array changes{EditableTextReplacement{4, 5, ""}};
    auto prepared = prepare(*fixture.document, changes, {4, 4});

    REQUIRE(prepared.state() == EditableDocumentPreparationState::PENDING);

    const auto error = refusal(finish(*fixture.document, prepared));

    REQUIRE(error.code == TextDocumentError::NOT_BOUNDARY);
    CHECK_FALSE(error.source.has_value());
    CHECK(prepared.state() != EditableDocumentPreparationState::PENDING);
    CHECK(prepared.state() != EditableDocumentPreparationState::EMPTY);
    CHECK(prepared.state() != EditableDocumentPreparationState::READY);
    CHECK(prepared.state() == EditableDocumentPreparationState::FAILED);

    const auto reads = fixture.baseline->calls;
    const auto metadataCalls = fixture.baseline->metadataCalls;
    const auto repeated = refusal(fixture.document->advanceEdit(prepared));

    CHECK(repeated.code == error.code);
    CHECK(repeated.textKind == error.textKind);
    CHECK(repeated.byteOffset == error.byteOffset);
    CHECK(prepared.state() == EditableDocumentPreparationState::FAILED);
    CHECK(fixture.baseline->calls == reads);
    CHECK(fixture.baseline->metadataCalls == metadataCalls);
    sameState(observe(*fixture.document), before);
    CHECK(readAll(*fixture.document) == fixture.baseline->bytes);
  });
}

TEST_CASE("transactions resume pending preparation after cancellation before advance") {
  worker([] {
    Fixture fixture("abcdef");
    const auto before = observe(*fixture.document);
    const std::array changes{EditableTextReplacement{1, 2, "XYZ"}};
    auto prepared = prepare(*fixture.document, changes, {4, 4});
    const auto reads = fixture.baseline->calls;
    const auto metadataCalls = fixture.baseline->metadataCalls;
    std::stop_source cancelled;

    REQUIRE(prepared.state() == EditableDocumentPreparationState::PENDING);
    cancelled.request_stop();

    const auto error = refusal(fixture.document->advanceEdit(prepared, cancelled.get_token()));

    REQUIRE(error.source.has_value());
    CHECK(error.source->code == SourceError::CANCELLED);
    CHECK(prepared.state() == EditableDocumentPreparationState::PENDING);
    CHECK(fixture.baseline->calls == reads);
    CHECK(fixture.baseline->metadataCalls == metadataCalls);
    sameState(observe(*fixture.document), before);

    std::stop_source resumed;
    const auto progress = take(fixture.document->advanceEdit(prepared, resumed.get_token()));

    CHECK(progress.bytesRead <= STEP_BYTES);
    CHECK(progress.bytesProcessed <= STEP_BYTES);
    REQUIRE(finish(*fixture.document, prepared).has_value());
    REQUIRE(prepared.state() == EditableDocumentPreparationState::READY);
    REQUIRE(fixture.document->commitEdit(std::move(prepared)).has_value());
    CHECK(prepared.state() == EditableDocumentPreparationState::EMPTY);
    CHECK(readAll(*fixture.document) == "aXYZcdef");
  });
}

TEST_CASE("transactions reject a final selection inside a newly joined regional-indicator pair") {
  worker([] {
    Fixture fixture("\xf0\x9f\x87\xa6|\xf0\x9f\x87\xa7");
    const auto before = observe(*fixture.document);
    const std::array changes{EditableTextReplacement{4, 5, ""}};
    auto begun =
      fixture.document->beginEdit(before.version, changes, {4, 4}, TextHistoryKind::PROGRAMMATIC, {STEP_BYTES, 1024});

    if (begun) {
      CHECK(refusal(finish(*fixture.document, *begun)).code == TextDocumentError::NOT_BOUNDARY);
    } else {
      REQUIRE_FALSE(begun.error().source.has_value());
      CHECK(begun.error().code == TextDocumentError::NOT_BOUNDARY);
    }

    sameState(observe(*fixture.document), before);
    CHECK(readAll(*fixture.document) == fixture.baseline->bytes);
  });
}

TEST_CASE("transactions qualify Undo Redo expected versions before changing the journal cursor") {
  worker([] {
    Fixture fixture("abc");
    const auto old = observe(*fixture.document).version;

    replace(*fixture.document, 0, 1, "X", {1, 1});

    const auto before = observe(*fixture.document);

    CHECK(refusal(fixture.document->beginUndo(old)).code == TextDocumentError::STALE);
    CHECK(refusal(fixture.document->beginRedo(old)).code == TextDocumentError::STALE);
    sameState(observe(*fixture.document), before);
    traverse(*fixture.document, true);
    CHECK(readAll(*fixture.document) == "abc");
  });
}

TEST_CASE("transactions preserve current state when a provider throws during preparation") {
  worker([] {
    Fixture fixture("abcdef");
    replace(*fixture.document, 0, 1, "Q", {1, 1});
    traverse(*fixture.document, true);

    const auto saved = take(fixture.document->beginSave("retained.txt"));

    REQUIRE(fixture.document->acknowledgeSave(saved).has_value());

    const auto before = observe(*fixture.document);
    const std::array changes{EditableTextReplacement{1, 2, "XYZ"}};
    auto prepared = prepare(*fixture.document, changes, {4, 4});

    fixture.baseline->failRead = true;

    const auto error = refusal(finish(*fixture.document, prepared));

    REQUIRE(error.source.has_value());
    CHECK(error.source->code == SourceError::NO_MEMORY);
    fixture.baseline->failRead = false;
    sameState(observe(*fixture.document), before);
    CHECK(readAll(*fixture.document) == "abcdef");
  });
}

TEST_CASE("transactions charge caller-held save metadata until its final owning ticket is released") {
  worker([] {
    Fixture fixture("abc");
    auto ticket = take(fixture.document->beginSave(std::string(4096, 't')));
    auto copy = ticket;

    fixture.document.reset();
    fixture.baseline.reset();
    CHECK(fixture.budget->usage().bytes > SourceBudget::ROOT_METADATA_BYTES);
    ticket = {};
    CHECK(copy.target().size() == 4096);
    CHECK(fixture.budget->usage().bytes > SourceBudget::ROOT_METADATA_BYTES);
    copy = {};
    CHECK(fixture.budget->usage().bytes == SourceBudget::ROOT_METADATA_BYTES);
  });
}

TEST_CASE("transactions preserve redo for an aggregate equal-byte batch across adjacent ranges") {
  worker([] {
    Fixture fixture("ab");

    replace(*fixture.document, 0, 1, "X", {1, 1});
    traverse(*fixture.document, true);

    const auto before = observe(*fixture.document);
    const std::array changes{EditableTextReplacement{0, 1, "ab"}, EditableTextReplacement{1, 2, ""}};
    auto prepared = prepare(*fixture.document, changes, {2, 2});
    const auto receipt = publish(*fixture.document, prepared);
    const auto after = observe(*fixture.document);

    CHECK_FALSE(receipt.changed);
    CHECK(after.version == before.version);
    CHECK(after.contentState == before.contentState);
    CHECK(after.canRedo);
    CHECK(readAll(*fixture.document) == "ab");
    traverse(*fixture.document, false);
    CHECK(readAll(*fixture.document) == "Xb");
  });
}

TEST_CASE("transactions reject ready staging after a selection-only equal-byte publication") {
  worker([] {
    Fixture fixture("abc");
    const std::array changes{EditableTextReplacement{1, 2, "X"}};
    auto earlier = prepare(*fixture.document, changes, {2, 2});

    REQUIRE(finish(*fixture.document, earlier).has_value());

    const auto before = observe(*fixture.document);
    const auto selectionOnly = replace(*fixture.document, 0, 1, "a", {1, 1});
    const auto after = observe(*fixture.document);

    CHECK_FALSE(selectionOnly.changed);
    CHECK(after.version == before.version);
    CHECK(after.contentState == before.contentState);
    CHECK(after.selection == EditableDocumentSelection{1, 1});
    CHECK(refusal(fixture.document->commitEdit(std::move(earlier))).code == TextDocumentError::STALE);
    sameState(observe(*fixture.document), after);
    CHECK(readAll(*fixture.document) == "abc");
  });
}

TEST_CASE("transactions preserve a savepoint acknowledged after READY preparation") {
  worker([] {
    Fixture fixture("abc");
    const auto ticket = take(fixture.document->beginSave("after-ready.txt"));
    const std::array changes{EditableTextReplacement{0, 1, "X"}};
    auto prepared = prepare(*fixture.document, changes, {1, 1});

    REQUIRE(finish(*fixture.document, prepared).has_value());
    REQUIRE(fixture.document->acknowledgeSave(ticket).has_value());
    take(fixture.document->commitEdit(std::move(prepared)));
    CHECK(fixture.document->savepoint().target() == "after-ready.txt");
    CHECK(observe(*fixture.document).dirty);
    traverse(*fixture.document, true);
    CHECK_FALSE(observe(*fixture.document).dirty);
    CHECK(fixture.document->savepoint().target() == "after-ready.txt");
  });
}

TEST_CASE("transactions retain inserted owning page bytes after Undo branch discard and model destruction") {
  Fixture fixture("abcdef");
  auto source = take(ByteDocumentSource::create(fixture.document, fixture.budget, {STEP_BYTES, 4096}));

  worker([&] {
    replace(*fixture.document, 0, 6, "new", {3, 3});

    const auto info = take(source->inspect());
    auto inserted = take(source->read({info.revision, 0, 3, 1}));

    traverse(*fixture.document, true);
    replace(*fixture.document, 0, 6, "branch", {6, 6});
    source.reset();
    fixture.document.reset();
    fixture.baseline.reset();
    CHECK(std::string(reinterpret_cast<const char *>(inserted.bytes().data()), inserted.bytes().size()) == "new");
    CHECK(fixture.budget->usage().pages == 1);
    inserted = {};
    CHECK(fixture.budget->usage().bytes == SourceBudget::ROOT_METADATA_BYTES);
  });
}

TEST_CASE("transactions reject a valid insertion that overflows a known uint64 extent") {
  worker([] {
    auto budget = take(SourceBudget::create());
    auto baseline = std::make_shared<SparseLines>();

    baseline->extent = std::numeric_limits<std::uint64_t>::max();

    auto document = take(EditableDocument::create(baseline, budget, {STEP_BYTES}));
    const auto before = observe(*document);
    const std::array changes{EditableTextReplacement{DISTANT, DISTANT, "xx"}};
    const auto error = refusal(document->beginEdit(before.version, changes, {DISTANT, DISTANT}));

    CHECK_FALSE(error.source.has_value());
    CHECK((error.code == TextDocumentError::EXHAUSTED || error.code == TextDocumentError::INVALID_ARGUMENT));
    CHECK(baseline->calls == 0);
    sameState(observe(*document), before);
  });
}

TEST_CASE("transactions retain a strong immutable physical revision owner when an external catalog advances") {
  worker([] {
    auto budget = take(SourceBudget::create());
    auto catalog = std::make_shared<const std::string>("old revision");
    auto provider = std::make_shared<MemoryDocumentProvider>(catalog, 29);
    auto document = take(EditableDocument::create(provider, budget));

    catalog = std::make_shared<const std::string>("new revision");
    replace(*document, 0, 3, "local", {5, 5});
    CHECK(readAll(*document) == "local revision");
    CHECK(*catalog == "new revision");
    traverse(*document, true);
    CHECK(readAll(*document) == "old revision");
  });
}

TEST_CASE("transactions bound aggregate base and candidate reads with a one-byte proof step") {
  worker([] {
    Fixture fixture("ab");
    const auto before = observe(*fixture.document);
    const std::array changes{EditableTextReplacement{0, 1, "ab"}, EditableTextReplacement{1, 2, ""}};
    auto prepared =
      take(fixture.document->beginEdit(before.version, changes, {2, 2}, TextHistoryKind::PROGRAMMATIC, {1, 1024}));
    bool ready{};

    for (std::size_t step = 0; step < MAX_PROOF_STEPS; ++step) {
      const auto requested = fixture.baseline->requested;
      const auto progress = take(fixture.document->advanceEdit(prepared));

      CHECK(progress.bytesRead <= 1);
      CHECK(progress.bytesProcessed <= 1);
      CHECK(fixture.baseline->requested - requested <= 1);

      if (progress.state == EditableDocumentPreparationState::READY) {
        ready = true;

        break;
      }
    }

    REQUIRE(ready);

    const auto receipt = take(fixture.document->commitEdit(std::move(prepared)));

    CHECK_FALSE(receipt.changed);
    CHECK(receipt.version == before.version);
    CHECK(readAll(*fixture.document) == "ab");
  });
}

TEST_CASE("transactions preserve live history through every allocation failure and publish without allocation") {
  worker([] {
    Fixture fixture("abcdef");

    replace(*fixture.document, 0, 1, "Q", {1, 1});
    traverse(*fixture.document, true);

    const auto saved = take(fixture.document->beginSave("before-fault.txt"));

    REQUIRE(fixture.document->acknowledgeSave(saved).has_value());

    const auto before = observe(*fixture.document);
    const auto retained = fixture.budget->usage().bytes;
    const std::array changes{EditableTextReplacement{1, 2, "XYZ"}};
    bool accepted{};
    std::size_t failures{};

    for (std::ptrdiff_t allowance = 0; allowance < 160; ++allowance) {
      allocationTest::remaining = allowance;

      auto begun =
        fixture.document->beginEdit(before.version, changes, {4, 4}, TextHistoryKind::PROGRAMMATIC, {STEP_BYTES, 1024});
      std::optional<EditableDocumentError> error;
      bool ready{};

      if (!begun) {
        error = begun.error();
      } else {
        for (std::size_t step = 0; step < MAX_PROOF_STEPS; ++step) {
          auto progress = fixture.document->advanceEdit(*begun);

          if (!progress) {
            error = progress.error();

            break;
          }

          if (progress->state == EditableDocumentPreparationState::READY) {
            ready = true;

            break;
          }
        }
      }

      allocationTest::remaining = -1;

      if (error) {
        REQUIRE(error->source.has_value());
        CHECK(error->source->code == SourceError::NO_MEMORY);
        sameState(observe(*fixture.document), before);
        CHECK(fixture.document->savepoint().target() == "before-fault.txt");
        begun = std::unexpected(*error);
        CHECK(fixture.budget->usage().bytes == retained);
        ++failures;

        continue;
      }

      REQUIRE(ready);
      allocationTest::remaining = 0;

      auto receipt = fixture.document->commitEdit(std::move(*begun));

      allocationTest::remaining = -1;
      REQUIRE(receipt.has_value());
      CHECK(readAll(*fixture.document) == "aXYZcdef");
      CHECK(fixture.document->savepoint().target() == "before-fault.txt");
      accepted = true;

      break;
    }

    CHECK(accepted);
    CHECK(failures > 0);
  });
}

TEST_CASE("transactions exclude an already pinned Undo target from nested provider budget peaks") {
  worker([] {
    Fixture fixture("abcdef");

    replace(*fixture.document, 0, 1, "X", {1, 1});
    replace(*fixture.document, 1, 2, "Y", {2, 2});

    const auto before = observe(*fixture.document);
    const auto retained = fixture.budget->usage().bytes;
    auto undo = take(fixture.document->beginUndo(before.version, {STEP_BYTES, 1024}));
    const auto operation = fixture.budget->usage().bytes - retained;

    fixture.baseline->workspaceBudget = fixture.budget;
    fixture.baseline->workspaceDemand = fixture.budget->options().maxBytes - fixture.budget->usage().bytes + 1;

    const auto error = refusal(finish(*fixture.document, undo));

    REQUIRE(error.source.has_value());
    CHECK(error.source->code == SourceError::WOULD_BLOCK);
    REQUIRE(error.source->budgetDemand.has_value());
    REQUIRE(error.source->budgetPeak.has_value());
    CHECK(error.source->budgetDemand->bytes == fixture.baseline->workspaceDemand);
    CHECK(error.source->budgetPeak->bytes == fixture.baseline->workspaceDemand + operation);
    sameState(observe(*fixture.document), before);
    undo = {};
    CHECK(fixture.budget->usage().bytes == retained);
  });
}

TEST_CASE("transactions evict whole groups at the configured count and retain exact Undo Redo states") {
  worker([] {
    EditableDocumentOptions options;

    options.history.maxOperations = 3;
    options.history.maxBytes = std::numeric_limits<std::size_t>::max();

    Fixture fixture("", options, {8 * 1024 * 1024});
    const auto identity = observe(*fixture.document).version.resource;
    std::string expected;

    for (std::size_t step = 0; step < 8; ++step) {
      const std::string inserted(1, static_cast<char>('a' + step));

      replace(*fixture.document, step, step, inserted, {step + 1, step + 1});
      expected += inserted;
      CHECK(readAll(*fixture.document) == expected);
    }

    for (std::size_t step = 0; step < 3; ++step) {
      traverse(*fixture.document, true);
      expected.pop_back();
      CHECK(readAll(*fixture.document) == expected);
    }

    CHECK(expected == "abcde");

    const auto oldest = observe(*fixture.document);
    const auto empty = refusal(fixture.document->beginUndo(oldest.version));

    CHECK(empty.code == TextDocumentError::EMPTY);
    sameState(observe(*fixture.document), oldest);

    for (std::size_t step = 5; step < 8; ++step) {
      traverse(*fixture.document, false);
      expected += static_cast<char>('a' + step);
      CHECK(readAll(*fixture.document) == expected);
    }

    const auto current = observe(*fixture.document);

    CHECK(expected == "abcdefgh");
    CHECK(current.version.resource == identity);
    CHECK(current.dirty);
    CHECK(current.canUndo);
    CHECK_FALSE(current.canRedo);
  });
}

TEST_CASE("transactions keep abandoned root ownership charged after whole-group eviction and model destruction") {
  worker([] {
    EditableDocumentOptions options;

    options.history.maxOperations = 1;
    options.history.maxBytes = std::numeric_limits<std::size_t>::max();

    Fixture fixture("", options);

    replace(*fixture.document, 0, 0, "first", {5, 5});

    const std::array changes{EditableTextReplacement{0, 1, "X"}};
    auto pinned = prepare(*fixture.document, changes, {1, 1});

    replace(*fixture.document, 0, 5, "second", {6, 6});
    replace(*fixture.document, 0, 6, "third", {5, 5});
    fixture.document.reset();
    fixture.baseline.reset();
    CHECK(fixture.budget->usage().bytes > SourceBudget::ROOT_METADATA_BYTES);
    pinned = {};
    CHECK(fixture.budget->usage().bytes == SourceBudget::ROOT_METADATA_BYTES);
  });
}

TEST_CASE("transactions map a valid uint64 batch without overflowing a temporary intermediate extent") {
  worker([] {
    auto budget = take(SourceBudget::create());
    auto baseline = std::make_shared<SparseLines>();

    baseline->extent = std::numeric_limits<std::uint64_t>::max();

    auto document = take(EditableDocument::create(baseline, budget, {STEP_BYTES}));
    const auto last = bookmark(*document, std::numeric_limits<std::uint64_t>::max() - 1, PositionAffinity::FORWARD);
    const std::array changes{EditableTextReplacement{DISTANT, DISTANT, "xx"},
                             EditableTextReplacement{DISTANT + 16, DISTANT + 18, ""}};
    auto prepared = prepare(*document, changes, {DISTANT + 2, DISTANT + 2});

    publish(*document, prepared);

    const auto current = observe(*document);
    const auto mapped = resolve(*document, last);

    CHECK(current.byteExtent == std::numeric_limits<std::uint64_t>::max());
    CHECK(mapped.state == PositionResolution::EXACT);
    CHECK(mapped.position.offset == std::numeric_limits<std::uint64_t>::max() - 1);
  });
}

TEST_CASE("transactions admit a tiny edit and Undo with a 4096-byte logical history budget") {
  worker([] {
    EditableDocumentOptions options;

    options.history.maxBytes = 4096;

    Fixture fixture("abc", options, {8 * 1024 * 1024});
    const auto before = observe(*fixture.document);

    replace(*fixture.document, 0, 1, "X", {1, 1});
    CHECK(readAll(*fixture.document) == "Xbc");
    CHECK(observe(*fixture.document).canUndo);
    traverse(*fixture.document, true);
    CHECK(readAll(*fixture.document) == "abc");
    CHECK(observe(*fixture.document).contentState == before.contentState);
    CHECK(observe(*fixture.document).canRedo);
  });
}

TEST_CASE("transactions reject a genuinely insufficient logical history budget without changing save state") {
  worker([] {
    EditableDocumentOptions options;

    options.history.maxBytes = 1;

    Fixture fixture("abc", options, {8 * 1024 * 1024});
    const auto saved = take(fixture.document->beginSave("logical-limit.txt"));

    REQUIRE(fixture.document->acknowledgeSave(saved).has_value());

    const auto before = observe(*fixture.document);
    const auto retained = fixture.budget->usage().bytes;
    const std::array changes{EditableTextReplacement{0, 1, "X"}};
    auto prepared = prepare(*fixture.document, changes, {1, 1});
    const auto error = refusal(finish(*fixture.document, prepared));

    CHECK_FALSE(error.source.has_value());
    CHECK(error.code == TextDocumentError::WOULD_BLOCK);
    sameState(observe(*fixture.document), before);
    CHECK(readAll(*fixture.document) == "abc");
    CHECK(fixture.document->savepoint().target() == "logical-limit.txt");
    prepared = {};
    CHECK(fixture.budget->usage().bytes == retained);
  });
}

TEST_CASE("transactions map both affinities across adjacent zero-insert deletions when Undo restores text") {
  worker([] {
    Fixture fixture("abcd");
    const std::array changes{EditableTextReplacement{1, 2, ""}, EditableTextReplacement{2, 3, ""}};
    auto prepared = prepare(*fixture.document, changes, {1, 1});

    publish(*fixture.document, prepared);
    CHECK(readAll(*fixture.document) == "ad");

    const auto forward = bookmark(*fixture.document, 1, PositionAffinity::FORWARD);
    const auto backward = bookmark(*fixture.document, 1, PositionAffinity::BACKWARD);

    traverse(*fixture.document, true);

    const auto forwardReply = resolve(*fixture.document, forward);
    const auto backwardReply = resolve(*fixture.document, backward);

    CHECK(readAll(*fixture.document) == "abcd");
    CHECK(forwardReply.state == PositionResolution::EXACT);
    CHECK(forwardReply.position.offset == 3);
    CHECK(backwardReply.state == PositionResolution::EXACT);
    CHECK(backwardReply.position.offset == 1);
  });
}

TEST_CASE("transactions refuse foreign advancement before allocating publication storage on another root") {
  worker([] {
    Fixture original("abc");
    Fixture foreign("xyz");
    const std::array changes{EditableTextReplacement{0, 1, "X"}};
    auto prepared = prepare(*original.document, changes, {1, 1});
    const auto foreignBytes = foreign.budget->usage().bytes;
    bool ready{};

    for (std::size_t step = 0; step < MAX_PROOF_STEPS; ++step) {
      const auto error = refusal(foreign.document->advanceEdit(prepared));

      CHECK_FALSE(error.source.has_value());
      CHECK(error.code == TextDocumentError::STALE);
      CHECK(foreign.budget->usage().bytes == foreignBytes);

      const auto progress = take(original.document->advanceEdit(prepared));

      if (progress.state == EditableDocumentPreparationState::READY) {
        ready = true;

        break;
      }
    }

    REQUIRE(ready);
    take(original.document->commitEdit(std::move(prepared)));
    CHECK(readAll(*original.document) == "Xbc");
    CHECK(readAll(*foreign.document) == "xyz");
    CHECK(foreign.budget->usage().bytes == foreignBytes);
  });
}

TEST_CASE("transactions reject an overflowing open-tail baseline translation before provider access") {
  worker([] {
    auto budget = take(SourceBudget::create());
    auto baseline = std::make_shared<SparseLines>();
    auto document = take(EditableDocument::create(baseline, budget, {STEP_BYTES}));

    replace(*document, 0, 2, "", {0, 0});

    const auto current = observe(*document);
    const auto calls = baseline->calls;
    const auto offset = baseline->lastOffset;
    std::array<std::byte, 1> destination;
    auto result =
      document->read({current.version.revision, std::numeric_limits<std::uint64_t>::max() - 1}, destination, {});

    REQUIRE_FALSE(result.has_value());
    CHECK(result.error().code == SourceError::POSITION_EXHAUSTED);
    CHECK(baseline->calls == calls);
    CHECK(baseline->lastOffset == offset);
  });
}

TEST_CASE("transactions reprove mapped Unicode coordinates after changing bookmark affinity") {
  worker([] {
    Fixture fixture("ab");
    const auto forward = bookmark(*fixture.document, 1, PositionAffinity::FORWARD);
    const auto backward = bookmark(*fixture.document, 1, PositionAffinity::BACKWARD);

    replace(*fixture.document, 1, 1, "\xcc\x81", {0, 0});

    const auto current = observe(*fixture.document);
    const auto session = take(ModelResource::create()).identity;
    const PositionRequest first{session, current.version.revision, 1, forward};
    const PositionRequest second{session, current.version.revision, 2, backward};
    const auto firstReply = resolveRequest(*fixture.document, first);
    const auto secondReply = resolveRequest(*fixture.document, second);

    CHECK(firstReply.state == PositionResolution::EXACT);
    CHECK(firstReply.position.offset == 3);
    CHECK(secondReply.state == PositionResolution::NEAREST);
    CHECK(secondReply.position.offset == 0);
  });
}

TEST_CASE("transactions reject conflicting same-sequence position intents without mixing proofs") {
  worker([] {
    Fixture fixture("ab");
    const auto forward = bookmark(*fixture.document, 1, PositionAffinity::FORWARD);
    const auto backward = bookmark(*fixture.document, 1, PositionAffinity::BACKWARD);

    replace(*fixture.document, 1, 1, "\xcc\x81", {0, 0});

    const auto current = observe(*fixture.document);
    const auto session = take(ModelResource::create()).identity;
    const PositionRequest original{session, current.version.revision, 1, forward};
    const PositionRequest conflicting{session, current.version.revision, 1, backward};

    REQUIRE(resolveRequest(*fixture.document, original).position.offset == 3);
    CHECK(refusal(fixture.document->resolve(conflicting)) == SourceError::INVALID_ARGUMENT);
    CHECK(resolveRequest(*fixture.document, original).position.offset == 3);
  });
}

TEST_CASE("transactions fast cancellation preserves a different cached position intent") {
  worker([] {
    Fixture fixture("ab");
    const auto forward = bookmark(*fixture.document, 1, PositionAffinity::FORWARD);
    const auto backward = bookmark(*fixture.document, 1, PositionAffinity::BACKWARD);

    replace(*fixture.document, 1, 1, "\xcc\x81", {0, 0});

    const auto current = observe(*fixture.document);
    const auto session = take(ModelResource::create()).identity;
    const PositionRequest original{session, current.version.revision, 1, forward};
    const PositionRequest conflicting{session, current.version.revision, 1, backward};

    REQUIRE(resolveRequest(*fixture.document, original).position.offset == 3);

    const auto calls = fixture.baseline->calls;
    std::stop_source stop;

    stop.request_stop();
    CHECK(refusal(fixture.document->resolve(conflicting, stop.get_token())) == SourceError::CANCELLED);
    CHECK(resolveRequest(*fixture.document, original).position.offset == 3);
    CHECK(fixture.baseline->calls == calls);
  });
}

TEST_CASE("transactions retain distant unknown-total addressability through prepare interleavings and Undo Redo") {
  worker([] {
    for (unsigned timing = 0; timing < 3; ++timing) {
      CAPTURE(timing);

      auto budget = take(SourceBudget::create());
      auto baseline = std::make_shared<SparseLines>();
      auto document = take(EditableDocument::create(baseline, budget, {STEP_BYTES}));
      const auto distant = bookmark(*document, 10000, PositionAffinity::FORWARD);

      if (timing == 0) {
        CHECK(resolve(*document, distant).position.offset == 10000);
      }

      const std::array changes{EditableTextReplacement{0, 0, "x"}};
      auto prepared = prepare(*document, changes, {1, 1});

      if (timing == 1) {
        CHECK(resolve(*document, distant).position.offset == 10000);
      }

      REQUIRE(finish(*document, prepared).has_value());

      if (timing == 2) {
        CHECK(resolve(*document, distant).position.offset == 10000);
      }

      const auto receipt = take(document->commitEdit(std::move(prepared)));
      const auto mapped = resolve(*document, distant);

      CHECK(mapped.state == PositionResolution::EXACT);
      CHECK(mapped.position.offset == 10001);
      CHECK_FALSE(observe(*document).byteExtent.has_value());
      CHECK(observe(*document).version == receipt.version);
      traverse(*document, true);
      CHECK(resolve(*document, distant).position.offset == 10000);
      traverse(*document, false);
      CHECK(resolve(*document, distant).position.offset == 10001);
      CHECK_FALSE(observe(*document).byteExtent.has_value());
    }
  });
}

TEST_CASE("transactions refuse an unrepresentable transformed addressability frontier without publication") {
  worker([] {
    auto budget = take(SourceBudget::create());
    auto baseline = std::make_shared<SparseLines>();
    auto document = take(EditableDocument::create(baseline, budget, {STEP_BYTES}));
    const auto last = bookmark(*document, std::numeric_limits<std::uint64_t>::max() - 1, PositionAffinity::FORWARD);

    CHECK(resolve(*document, last).position.offset == std::numeric_limits<std::uint64_t>::max() - 1);

    const auto before = observe(*document);
    const std::array changes{EditableTextReplacement{0, 0, "xx"}};
    auto begun =
      document->beginEdit(before.version, changes, {2, 2}, TextHistoryKind::PROGRAMMATIC, {STEP_BYTES, 1024});
    std::optional<EditableDocumentError> error;

    if (!begun) {
      error = begun.error();
    } else {
      auto finished = finish(*document, *begun);

      if (!finished) {
        error = finished.error();
      } else {
        auto committed = document->commitEdit(std::move(*begun));

        REQUIRE_FALSE(committed.has_value());
        error = committed.error();
      }
    }

    REQUIRE(error.has_value());

    if (error->source) {
      CHECK(error->source->code == SourceError::POSITION_EXHAUSTED);
    } else {
      CHECK(error->code == TextDocumentError::EXHAUSTED);
    }

    sameState(observe(*document), before);
  });
}

TEST_CASE("transactions extend every preparation read budget failure by exactly their owned transient overlap") {
  worker([] {
    const std::array changes{EditableTextReplacement{0, 0, "a"}, EditableTextReplacement{3, 4, ""}};
    Fixture reference("aaaa");
    auto complete = take(reference.document->beginEdit(observe(*reference.document).version, changes, {0, 0},
                                                       TextHistoryKind::PROGRAMMATIC, {1, 1024}));
    const auto initialCalls = reference.baseline->calls;

    REQUIRE(finish(*reference.document, complete).has_value());

    const auto calls = reference.baseline->calls - initialCalls;

    REQUIRE(calls > 0);

    for (std::size_t failure = 1; failure <= calls; ++failure) {
      CAPTURE(failure);
      CAPTURE(calls);

      Fixture fixture("aaaa");
      const auto before = observe(*fixture.document);
      const auto retained = fixture.budget->usage();
      auto prepared =
        take(fixture.document->beginEdit(before.version, changes, {0, 0}, TextHistoryKind::PROGRAMMATIC, {1, 1024}));

      fixture.baseline->workspaceBudget = fixture.budget;
      fixture.baseline->dynamicWorkspace = true;
      fixture.baseline->failReadAt = fixture.baseline->calls + failure;

      const auto error = refusal(finish(*fixture.document, prepared));

      checkOwnedBudgetPeak(error, *fixture.baseline, retained);
      sameState(observe(*fixture.document), before);
    }
  });
}

TEST_CASE("transactions extend every preparation metadata budget failure by exactly their owned transient overlap") {
  worker([] {
    const std::array changes{EditableTextReplacement{0, 0, "a"}, EditableTextReplacement{3, 4, ""}};
    Fixture reference("aaaa");
    auto complete = take(reference.document->beginEdit(observe(*reference.document).version, changes, {0, 0},
                                                       TextHistoryKind::PROGRAMMATIC, {1, 1024}));
    const auto initialCalls = reference.baseline->metadataCalls;

    REQUIRE(finish(*reference.document, complete).has_value());

    const auto calls = reference.baseline->metadataCalls - initialCalls;

    REQUIRE(calls > 0);

    for (std::size_t failure = 1; failure <= calls; ++failure) {
      CAPTURE(failure);
      CAPTURE(calls);

      Fixture fixture("aaaa");
      const auto before = observe(*fixture.document);
      const auto retained = fixture.budget->usage();
      auto prepared =
        take(fixture.document->beginEdit(before.version, changes, {0, 0}, TextHistoryKind::PROGRAMMATIC, {1, 1024}));

      fixture.baseline->workspaceBudget = fixture.budget;
      fixture.baseline->dynamicWorkspace = true;
      fixture.baseline->failReadAt = std::numeric_limits<std::size_t>::max();
      fixture.baseline->failMetadataAt = fixture.baseline->metadataCalls + failure;

      const auto error = refusal(finish(*fixture.document, prepared));

      checkOwnedBudgetPeak(error, *fixture.baseline, retained);
      sameState(observe(*fixture.document), before);
    }
  });
}

TEST_CASE("transactions extend a prepublication metadata failure without counting pinned storage twice") {
  worker([] {
    Fixture fixture("abc");

    replace(*fixture.document, 0, 1, "Q", {1, 1});

    const auto before = observe(*fixture.document);
    const auto retained = fixture.budget->usage();
    const std::array changes{EditableTextReplacement{1, 2, "X"}};
    auto prepared = prepare(*fixture.document, changes, {2, 2});

    REQUIRE(finish(*fixture.document, prepared).has_value());

    fixture.baseline->workspaceBudget = fixture.budget;
    fixture.baseline->dynamicWorkspace = true;
    fixture.baseline->failReadAt = std::numeric_limits<std::size_t>::max();
    fixture.baseline->failMetadataAt = fixture.baseline->metadataCalls + 1;

    const auto error = refusal(fixture.document->commitEdit(std::move(prepared)));

    checkOwnedBudgetPeak(error, *fixture.baseline, retained);
    CHECK(prepared.state() == EditableDocumentPreparationState::READY);
    sameState(observe(*fixture.document), before);
  });
}

TEST_CASE("transactions keep accepted prefix windows and Undo Redo usable after late extent exhaustion") {
  worker([] {
    for (const bool retainMetadata : {false, true}) {
      CAPTURE(retainMetadata);

      auto budget = take(SourceBudget::create());
      auto baseline = std::make_shared<SparseLines>();

      baseline->discoveryExtent = std::numeric_limits<std::uint64_t>::max();
      baseline->retainDiscoveredExtent = retainMetadata;

      auto document = take(EditableDocument::create(baseline, budget, {STEP_BYTES}));
      const auto initial = observe(*document);
      const auto accepted = replace(*document, 0, 0, "x", {1, 1});
      const auto exhausted = refusal(document->discoverExtent({}));

      CHECK(exhausted.code == SourceError::POSITION_EXHAUSTED);

      const auto bounded = take(document->metadata({}));
      const auto current = observe(*document);

      CHECK(bounded.dataRevision == accepted.version.revision);
      CHECK_FALSE(bounded.byteExtent.has_value());
      CHECK(current.version == accepted.version);
      CHECK(current.contentState == accepted.contentState);
      CHECK_FALSE(current.sourceFailure.has_value());
      CHECK(current.canUndo);
      CHECK(readAt(*document, 0, 1) == "x");

      const auto undone = traverse(*document, true);
      const auto restored = observe(*document);

      CHECK(restored.byteExtent == std::numeric_limits<std::uint64_t>::max());
      CHECK(restored.contentState == initial.contentState);
      CHECK(restored.version.resource == initial.version.resource);
      CHECK(restored.version == undone.version);
      CHECK_FALSE(restored.dirty);
      CHECK(restored.canRedo);
      CHECK(readAt(*document, 0, 1) == "\n");

      const auto redone = traverse(*document, false);
      const auto repeated = observe(*document);

      CHECK(repeated.version == redone.version);
      CHECK(repeated.contentState == accepted.contentState);
      CHECK_FALSE(repeated.byteExtent.has_value());
      CHECK_FALSE(repeated.sourceFailure.has_value());
      CHECK(repeated.canUndo);
      CHECK(readAt(*document, 0, 1) == "x");
      CHECK(refusal(document->discoverExtent({})).code == SourceError::POSITION_EXHAUSTED);
      traverse(*document, true);
      CHECK(observe(*document).byteExtent == std::numeric_limits<std::uint64_t>::max());
      CHECK(readAt(*document, 0, 1) == "\n");
    }
  });
}

TEST_CASE("transactions allow a bounded repair edit after late discovery of an unrepresentable accepted total") {
  worker([] {
    auto budget = take(SourceBudget::create());
    auto baseline = std::make_shared<SparseLines>();

    baseline->discoveryExtent = std::numeric_limits<std::uint64_t>::max();

    auto document = take(EditableDocument::create(baseline, budget, {STEP_BYTES}));
    const auto initial = observe(*document);
    const auto accepted = replace(*document, 0, 0, "x", {1, 1});

    CHECK(refusal(document->discoverExtent({})).code == SourceError::POSITION_EXHAUSTED);

    const auto repaired = replace(*document, 0, 1, "", {0, 0});
    const auto current = observe(*document);

    CHECK(current.version == repaired.version);
    CHECK(current.version.resource == initial.version.resource);
    CHECK(current.version.revision == accepted.version.revision + 1);
    CHECK(current.byteExtent == std::numeric_limits<std::uint64_t>::max());
    CHECK_FALSE(current.sourceFailure.has_value());
    CHECK(current.canUndo);
    CHECK(readAt(*document, 0, 1) == "\n");
    traverse(*document, true);
    CHECK_FALSE(observe(*document).byteExtent.has_value());
    CHECK(readAt(*document, 0, 1) == "x");
    traverse(*document, true);
    CHECK(observe(*document).byteExtent == std::numeric_limits<std::uint64_t>::max());
    CHECK(observe(*document).contentState == initial.contentState);
  });
}

TEST_CASE("transactions still refuse a new overflowing edit after late EOF without blocking bounded recovery") {
  worker([] {
    auto budget = take(SourceBudget::create());
    auto baseline = std::make_shared<SparseLines>();

    baseline->discoveryExtent = std::numeric_limits<std::uint64_t>::max();

    auto document = take(EditableDocument::create(baseline, budget, {STEP_BYTES}));

    replace(*document, 0, 0, "x", {1, 1});
    CHECK(refusal(document->discoverExtent({})).code == SourceError::POSITION_EXHAUSTED);

    const auto before = observe(*document);
    const std::array changes{EditableTextReplacement{0, 1, "xx"}};
    auto begun =
      document->beginEdit(before.version, changes, {2, 2}, TextHistoryKind::PROGRAMMATIC, {STEP_BYTES, 1024});
    std::optional<EditableDocumentError> error;

    if (!begun) {
      error = begun.error();
    } else {
      auto finished = finish(*document, *begun);

      if (!finished) {
        error = finished.error();
      } else {
        auto committed = document->commitEdit(std::move(*begun));

        REQUIRE_FALSE(committed.has_value());
        error = committed.error();
      }
    }

    REQUIRE(error.has_value());

    if (error->source) {
      CHECK(error->source->code == SourceError::POSITION_EXHAUSTED);
    } else {
      CHECK(error->code == TextDocumentError::EXHAUSTED);
    }

    sameState(observe(*document), before);
    CHECK(readAt(*document, 0, 1) == "x");
    traverse(*document, true);
    CHECK(observe(*document).byteExtent == std::numeric_limits<std::uint64_t>::max());
  });
}

TEST_CASE("transactions explicit history selection restores the view position on Undo") {
  worker([] {
    Fixture fixture("abcdef");
    const auto initial = observe(*fixture.document);
    const std::array changes{EditableTextReplacement{5, 5, "X"}};
    auto prepared = take(fixture.document->beginEditWithSelection(initial.version, changes, {5, 5}, {6, 6},
                                                                  TextHistoryKind::TYPING, {STEP_BYTES, 1024}));

    sameState(observe(*fixture.document), initial);
    REQUIRE(finish(*fixture.document, prepared).has_value());
    sameState(observe(*fixture.document), initial);

    const auto receipt = take(fixture.document->commitEdit(std::move(prepared)));

    CHECK(receipt.selection == EditableDocumentSelection{6, 6});
    CHECK(readAll(*fixture.document) == "abcdeXf");
    CHECK(traverse(*fixture.document, true).selection == EditableDocumentSelection{5, 5});
    CHECK(readAll(*fixture.document) == "abcdef");
    CHECK(traverse(*fixture.document, false).selection == EditableDocumentSelection{6, 6});
    CHECK(readAll(*fixture.document) == "abcdeXf");
  });
}

TEST_CASE("transactions explicit history selection preserves both backward endpoints") {
  worker([] {
    Fixture fixture("abcdef");
    const auto initial = observe(*fixture.document);
    const std::array changes{EditableTextReplacement{2, 5, "X"}};
    auto prepared = take(fixture.document->beginEditWithSelection(initial.version, changes, {2, 5}, {3, 3},
                                                                  TextHistoryKind::REPLACEMENT, {STEP_BYTES, 1024}));

    publish(*fixture.document, prepared);
    CHECK(traverse(*fixture.document, true).selection == EditableDocumentSelection{2, 5});
    CHECK(readAll(*fixture.document) == "abcdef");
    CHECK(traverse(*fixture.document, false).selection == EditableDocumentSelection{3, 3});
  });
}

TEST_CASE("transactions explicit history selection proves the base before any publication") {
  worker([] {
    for (const auto before : {EditableDocumentSelection{1, 1}, EditableDocumentSelection{0, 2}}) {
      Fixture fixture("e\xcc\x81z");
      const auto initial = observe(*fixture.document);
      const std::array changes{EditableTextReplacement{3, 3, "X"}};
      auto prepared = take(fixture.document->beginEditWithSelection(initial.version, changes, before, {4, 4},
                                                                    TextHistoryKind::TYPING, {STEP_BYTES, 1024}));
      const auto error = refusal(finish(*fixture.document, prepared));

      CHECK(error.textKind == TextErrorKind::NOT_BOUNDARY);
      sameState(observe(*fixture.document), initial);
      CHECK(readAll(*fixture.document) == "e\xcc\x81z");
    }
  });
}

TEST_CASE("transactions explicit history selection reprepare keeps the exact target after selection-only staleness") {
  worker([] {
    Fixture fixture("abcdef");
    const auto initial = observe(*fixture.document);
    const std::array changes{EditableTextReplacement{5, 5, "X"}};
    auto pending = take(fixture.document->beginEditWithSelection(initial.version, changes, {5, 5}, {6, 6},
                                                                 TextHistoryKind::TYPING, {STEP_BYTES, 1024}));
    auto foreign =
      take(fixture.document->beginEdit(initial.version, {}, {2, 2}, TextHistoryKind::PROGRAMMATIC, {STEP_BYTES, 1024}));

    publish(*fixture.document, foreign);

    const auto current = observe(*fixture.document);

    CHECK(current.version == initial.version);
    CHECK(current.selection == EditableDocumentSelection{2, 2});
    CHECK(refusal(fixture.document->advanceEdit(pending)).code == TextDocumentError::STALE);
    sameState(observe(*fixture.document), current);

    auto retry = take(fixture.document->beginEditWithSelection(initial.version, changes, {5, 5}, {6, 6},
                                                               TextHistoryKind::TYPING, {STEP_BYTES, 1024}));

    publish(*fixture.document, retry);
    CHECK(readAll(*fixture.document) == "abcdeXf");
    CHECK(traverse(*fixture.document, true).selection == EditableDocumentSelection{5, 5});
  });
}

TEST_CASE("transactions legacy beginEdit accepts an empty history-kind initializer") {
  worker([] {
    Fixture fixture("abc");
    const auto initial = observe(*fixture.document);
    const std::array changes{EditableTextReplacement{0, 0, "X"}};
    auto prepared = fixture.document->beginEdit(initial.version, changes, {1, 1}, {});

    REQUIRE(prepared.has_value());
  });
}

TEST_CASE("transactions explicit history selection rejects invalid before edges for empty and equal-byte edits") {
  worker([] {
    for (const bool empty : {false, true}) {
      Fixture fixture("e\xcc\x81z");

      replace(*fixture.document, 3, 4, "q", {4, 4});
      traverse(*fixture.document, true);

      const auto initial = observe(*fixture.document);
      const std::array equal{EditableTextReplacement{3, 4, "z"}};
      const auto changes = empty ? std::span<const EditableTextReplacement>{} : std::span(equal);
      auto prepared = take(fixture.document->beginEditWithSelection(initial.version, changes, {1, 1}, {0, 0},
                                                                    TextHistoryKind::PROGRAMMATIC, {STEP_BYTES, 1024}));
      const auto error = refusal(finish(*fixture.document, prepared));

      CHECK(error.textKind == TextErrorKind::NOT_BOUNDARY);
      CHECK(initial.canRedo);
      sameState(observe(*fixture.document), initial);
      CHECK(readAll(*fixture.document) == "e\xcc\x81z");
    }
  });
}

TEST_CASE("transactions explicit history selection rejects an out-of-range before edge") {
  worker([] {
    Fixture fixture("abc");
    const auto initial = observe(*fixture.document);
    const std::array changes{EditableTextReplacement{0, 0, "X"}};
    auto prepared = take(fixture.document->beginEditWithSelection(initial.version, changes, {0, 4}, {1, 1},
                                                                  TextHistoryKind::TYPING, {STEP_BYTES, 1024}));
    const auto error = refusal(finish(*fixture.document, prepared));

    REQUIRE(error.source.has_value());
    CHECK(error.source->code == SourceError::INVALID_ARGUMENT);
    sameState(observe(*fixture.document), initial);
  });
}

TEST_CASE("transactions explicit history selection remains bounded at distant one-byte reads") {
  worker([] {
    auto budget = take(SourceBudget::create());
    auto provider = std::make_shared<SparseLines>();
    auto document = take(EditableDocument::create(provider, budget, {1}));
    const auto initial = observe(*document);
    const std::array changes{EditableTextReplacement{DISTANT, DISTANT, "X"}};
    auto prepared =
      take(document->beginEditWithSelection(initial.version, changes, {DISTANT, DISTANT - 1},
                                            {DISTANT + 1, DISTANT + 1}, TextHistoryKind::TYPING, {1, 1024}));
    bool ready{};

    for (std::size_t step = 0; step < MAX_PROOF_STEPS; ++step) {
      const auto progress = take(document->advanceEdit(prepared));

      CHECK(progress.bytesRead <= 1);
      CHECK(progress.bytesProcessed <= 1);

      if (progress.state == EditableDocumentPreparationState::READY) {
        ready = true;

        break;
      }
    }

    REQUIRE(ready);
    sameState(observe(*document), initial);

    const auto receipt = take(document->commitEdit(std::move(prepared)));

    CHECK(receipt.selection == EditableDocumentSelection{DISTANT + 1, DISTANT + 1});
    CHECK(traverse(*document, true).selection == EditableDocumentSelection{DISTANT, DISTANT - 1});
    CHECK(provider->lowest > DISTANT - 100);
  });
}

TEST_CASE("transactions explicit history selection cancels and refuses provider budget before publication") {
  worker([] {
    for (const bool cancel : {false, true}) {
      Fixture fixture("abcdef");
      const auto initial = observe(*fixture.document);
      const std::array changes{EditableTextReplacement{5, 5, "X"}};
      auto prepared = take(fixture.document->beginEditWithSelection(initial.version, changes, {5, 5}, {6, 6},
                                                                    TextHistoryKind::TYPING, {STEP_BYTES, 1024}));
      std::stop_source stop;

      if (cancel) {
        stop.request_stop();
      } else {
        fixture.baseline->workspaceBudget = fixture.budget;
        fixture.baseline->workspaceDemand = fixture.budget->options().maxBytes;
        fixture.baseline->failReadAt = fixture.baseline->calls + 1;
      }

      const auto error = refusal(fixture.document->advanceEdit(prepared, stop.get_token()));

      REQUIRE(error.source.has_value());
      CHECK(error.source->code == (cancel ? SourceError::CANCELLED : SourceError::WOULD_BLOCK));
      fixture.baseline->workspaceBudget.reset();
      sameState(observe(*fixture.document), initial);
    }
  });
}

TEST_CASE("transactions explicit history selection publishes READY without allocation") {
  worker([] {
    Fixture fixture("abcdef");
    const auto initial = observe(*fixture.document);
    const std::array changes{EditableTextReplacement{5, 5, "X"}};
    auto prepared = take(fixture.document->beginEditWithSelection(initial.version, changes, {5, 5}, {6, 6},
                                                                  TextHistoryKind::TYPING, {STEP_BYTES, 1024}));

    REQUIRE(finish(*fixture.document, prepared).has_value());
    allocationTest::remaining = 0;

    auto receipt = fixture.document->commitEdit(std::move(prepared));

    allocationTest::remaining = -1;
    REQUIRE(receipt.has_value());
    CHECK(receipt->selection == EditableDocumentSelection{6, 6});
    CHECK(traverse(*fixture.document, true).selection == EditableDocumentSelection{5, 5});
  });
}

TEST_CASE("transactions explicit history selection proves distant endpoints without scanning their interval") {
  worker([] {
    auto budget = take(SourceBudget::create());
    auto provider = std::make_shared<SparseLines>();
    auto document = take(EditableDocument::create(provider, budget, {STEP_BYTES}));
    const auto initial = observe(*document);
    const std::array changes{EditableTextReplacement{0, 0, "X"}};
    auto prepared = take(document->beginEditWithSelection(initial.version, changes, {DISTANT, 0}, {1, 1},
                                                          TextHistoryKind::PROGRAMMATIC, {STEP_BYTES, 1024}));

    REQUIRE(finish(*document, prepared).has_value());
    CHECK(provider->requested < 1024);
    CHECK(provider->calls < 256);
    sameState(observe(*document), initial);

    publish(*document, prepared);
    CHECK(traverse(*document, true).selection == EditableDocumentSelection{DISTANT, 0});
  });
}

TEST_CASE("transactions selection endpoints do not certify malformed unexamined interior") {
  worker([] {
    for (const bool explicitBefore : {false, true}) {
      Fixture fixture("ab\xff"
                      "cdef");
      const auto initial = observe(*fixture.document);
      const std::array changes{EditableTextReplacement{6, 7, "F"}};
      auto prepared = take(
        explicitBefore ? fixture.document->beginEditWithSelection(initial.version, changes, {1, 6}, {1, 6},
                                                                  TextHistoryKind::PROGRAMMATIC, {STEP_BYTES, 1024})
                       : fixture.document->beginEdit(initial.version, changes, {1, 6}, TextHistoryKind::PROGRAMMATIC,
                                                     {STEP_BYTES, 1024}));

      const auto receipt = publish(*fixture.document, prepared);

      CHECK(receipt.selection == EditableDocumentSelection{1, 6});
      CHECK(readAll(*fixture.document) == "ab\xff"
                                          "cdeF");

      if (explicitBefore) {
        CHECK(traverse(*fixture.document, true).selection == EditableDocumentSelection{1, 6});
      }
    }
  });
}
