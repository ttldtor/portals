// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <doctest.h>

#include <portals/text_annotations.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <limits>
#include <new>
#include <optional>
#include <thread>
#include <utility>

namespace allocationTest {
thread_local std::ptrdiff_t remaining{-1};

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

using namespace portals;

namespace {

std::shared_ptr<SourceBudget> rootBudget(SourceBudgetOptions options = {}) {
  auto budget = SourceBudget::create(options);

  REQUIRE(budget);

  return *budget;
}

TextAnnotationKey keyFor(std::string_view text) {
  const auto resource = ModelResource::create();

  REQUIRE(resource);

  TextAnnotationKey key;

  key.resource = *resource;
  key.session = resource->identity;
  key.revision = 1;
  key.backend = "test.annotations";
  key.backendVersion = "1";
  key.sourceLength = text.size();

  return key;
}

TextAnnotationLimits smallLimits() {
  TextAnnotationLimits limits;

  limits.maxRoles = 8;
  limits.maxRoleBytes = 256;
  limits.maxRuns = 32;
  limits.maxResultBytes = *TextAnnotationBuilder::storageBytes(limits.maxRoles, limits.maxRoleBytes, limits.maxRuns);

  return limits;
}

template <class Function> auto withAllocationLimit(std::ptrdiff_t count, Function &&function) {
  struct Restore {
    ~Restore() {
      allocationTest::remaining = -1;
    }
  } restore;

  allocationTest::remaining = count;

  return std::forward<Function>(function)();
}

std::shared_ptr<const TextAnnotationSnapshot> snapshotFor(std::shared_ptr<SourceBudget> budget,
                                                          std::string_view text = "select 1") {
  auto snapshot = TextAnnotationSnapshot::create(keyFor(text), text, std::move(budget), smallLimits());

  REQUIRE(snapshot);

  return *snapshot;
}

std::shared_ptr<const TextAnnotations> resultFor(std::shared_ptr<const TextAnnotationSnapshot> snapshot) {
  auto builder = TextAnnotationBuilder::create(snapshot);

  REQUIRE(builder);

  auto role = builder->internRole("syntax.keyword", SemanticRole::KEYWORD);

  REQUIRE(role);

  if (!snapshot->text().empty()) {
    REQUIRE(builder->append({0, snapshot->text().size(), *role}));
  }

  auto result = builder->finish({0, snapshot->text().size(), DocumentSyntaxAccuracy::EXACT, true});

  REQUIRE(result);

  return *result;
}

} // namespace

TEST_CASE("snapshots own original UTF-8 and key strings without normalization") {
  auto budget = rootBudget();
  std::string text = "a\xcc\x81\r\n\xf0\x9f\x98\x80";
  auto key = keyFor(text);

  key.region = std::string(80, 'r');

  auto snapshot = TextAnnotationSnapshot::create(key, text, budget, smallLimits());

  REQUIRE(snapshot);

  key.region = "changed";
  text.assign("changed");

  CHECK((*snapshot)->text() == "a\xcc\x81\r\n\xf0\x9f\x98\x80");
  CHECK(std::string_view((*snapshot)->key().region) == std::string(80, 'r'));
  CHECK((*snapshot)->scalarBoundary(1)); // Scalar boundary inside an EGC is valid for annotations only.
  CHECK_FALSE((*snapshot)->scalarBoundary(2));
  CHECK((*snapshot)->scalarBoundary(4)); // CRLF is preserved; layout chooses its whole glyph.
  CHECK_FALSE((*snapshot)->scalarBoundary(6));
  CHECK((*snapshot)->scalarBoundary(9));
  CHECK_FALSE((*snapshot)->scalarBoundary(10));
}

TEST_CASE("snapshot rejects malformed UTF-8 and invalid semantic qualification") {
  auto budget = rootBudget();
  const std::array<std::string_view, 7> malformed = {
    "\x80", "\xc0\xaf", "\xe0\x80\x80", "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xe2\x82", "\xc2x"};

  for (const auto text : malformed) {
    const auto snapshot = TextAnnotationSnapshot::create(keyFor(text), text, budget);

    REQUIRE_FALSE(snapshot);
    CHECK(snapshot.error() == SourceError::INVALID_ARGUMENT);
  }

  auto key = keyFor("abc");

  key.sourceLength = 2;

  CHECK(TextAnnotationSnapshot::create(key, "abc", budget).error() == SourceError::INVALID_ARGUMENT);

  key.sourceLength = 3;
  key.sourceOffset = std::numeric_limits<std::uint64_t>::max() - 1;

  CHECK(TextAnnotationSnapshot::create(key, "abc", budget).error() == SourceError::INVALID_ARGUMENT);

  key.sourceOffset = 0;
  key.region.clear();

  CHECK(TextAnnotationSnapshot::create(key, "abc", budget).error() == SourceError::INVALID_ARGUMENT);
}

TEST_CASE("snapshot limits and root admission fail before retaining storage") {
  auto budget = rootBudget();
  const auto baseline = budget->usage().bytes;
  auto key = keyFor("abcd");
  auto limits = smallLimits();

  limits.maxSnapshotBytes = 3;

  CHECK(TextAnnotationSnapshot::create(key, "abcd", budget, limits).error() == SourceError::PAGE_TOO_LARGE);

  limits.maxSnapshotBytes = 4;
  limits.maxKeyBytes = 1;

  CHECK(TextAnnotationSnapshot::create(key, "abcd", budget, limits).error() == SourceError::PAGE_TOO_LARGE);
  CHECK(budget->usage().bytes == baseline);

  auto occupied = budget->reserve({budget->options().maxBytes - baseline, 0, 0, 0});

  REQUIRE(occupied);
  CHECK(TextAnnotationSnapshot::create(key, "abcd", budget).error() == SourceError::WOULD_BLOCK);
}

TEST_CASE("semantic region and representation prevent equal-sized region collisions") {
  auto budget = rootBudget();
  auto first = keyFor("same");
  auto second = first;

  second.region = "second-region";

  CHECK_FALSE(first == second);

  second = first;
  second.representation = "canonical-lf";

  CHECK_FALSE(first == second);

  second = first;
  ++second.revision; // Undo to the same bytes does not reuse an old revision.

  CHECK_FALSE(first == second);
}

TEST_CASE("builder preserves unknown keys and validates direct fallbacks") {
  auto snapshot = snapshotFor(rootBudget(), "abcdef");
  auto builder = TextAnnotationBuilder::create(snapshot);

  REQUIRE(builder);

  const auto unknown = builder->internRole("reader.future-role", SemanticRole::IDENTIFIER);

  REQUIRE(unknown);
  CHECK(builder->internRole("reader.future-role", SemanticRole::IDENTIFIER) == unknown);
  CHECK(builder->internRole("reader.future-role", SemanticRole::STRING).error() == SourceError::INVALID_ARGUMENT);
  CHECK(builder->internRole("not-namespaced", SemanticRole::NORMAL).error() == SourceError::INVALID_ARGUMENT);
  CHECK(builder->internRole("reader..bad", SemanticRole::NORMAL).error() == SourceError::INVALID_ARGUMENT);
  CHECK(builder->internRole("reader.bad", static_cast<SemanticRole>(99)).error() == SourceError::INVALID_ARGUMENT);
  REQUIRE(builder->append({1, 2, *unknown}));
  REQUIRE(builder->append({3, 1, *unknown}));

  auto result = builder->finish({0, 6, DocumentSyntaxAccuracy::EXACT, true});

  REQUIRE(result);
  REQUIRE((*result)->roles().size() == 1);
  CHECK((*result)->roles()[0].key == "reader.future-role");
  CHECK((*result)->roles()[0].fallback == SemanticRole::IDENTIFIER);
  REQUIRE((*result)->runs().size() == 1);
  CHECK((*result)->runs()[0].byteOffset == 1);
  CHECK((*result)->runs()[0].byteLength == 3);
  CHECK(builder->append({4, 1, 0}).error() == SourceError::CLOSED);
}

TEST_CASE("builder rejects overlap, invalid ranges, split scalars and false exact completion") {
  auto snapshot = snapshotFor(rootBudget(), "a\xcc\x81\r\nb");
  auto builder = TextAnnotationBuilder::create(snapshot);

  REQUIRE(builder);

  auto role = builder->internRole("syntax.keyword", SemanticRole::KEYWORD);

  REQUIRE(role);
  CHECK(builder->append({0, 0, *role}).error() == SourceError::INVALID_ARGUMENT);
  CHECK(builder->append({0, 7, *role}).error() == SourceError::INVALID_ARGUMENT);
  CHECK(builder->append({0, 1, 2}).error() == SourceError::INVALID_ARGUMENT);
  CHECK(builder->append({1, 1, *role}).error() == SourceError::INVALID_ARGUMENT);
  CHECK(builder->append({2, 1, *role}).error() == SourceError::INVALID_ARGUMENT);
  REQUIRE(builder->append({1, 2, *role}));
  CHECK(builder->append({0, 1, *role}).error() == SourceError::INVALID_ARGUMENT);
  CHECK(builder->finish({0, 6, DocumentSyntaxAccuracy::EXACT, false}).error() == SourceError::INVALID_ARGUMENT);
  CHECK(builder->finish({2, 3, DocumentSyntaxAccuracy::PREVIEW, true}).error() == SourceError::INVALID_ARGUMENT);
  CHECK(builder->finish({3, 3, DocumentSyntaxAccuracy::EXACT, true}).error() == SourceError::INVALID_ARGUMENT);
  REQUIRE(builder->finish({0, 6, DocumentSyntaxAccuracy::PREVIEW, true}));
}

TEST_CASE("builder storage limits remain separate from source and root credits") {
  auto budget = rootBudget();
  auto limits = smallLimits();

  limits.maxRoles = 1;
  limits.maxRuns = 1;
  limits.maxRoleBytes = 14;

  auto snapshot = TextAnnotationSnapshot::create(keyFor("abc"), "abc", budget, limits);

  REQUIRE(snapshot);

  auto builder = TextAnnotationBuilder::create(*snapshot);

  REQUIRE(builder);

  auto role = builder->internRole("syntax.keyword", SemanticRole::KEYWORD);

  REQUIRE(role);
  CHECK(builder->internRole("syntax.string", SemanticRole::STRING).error() == SourceError::PAGE_TOO_LARGE);
  REQUIRE(builder->append({0, 1, *role}));
  CHECK(builder->append({2, 1, *role}).error() == SourceError::PAGE_TOO_LARGE);

  const auto overflow = TextAnnotationBuilder::storageBytes(1, 1, std::numeric_limits<std::size_t>::max());

  CHECK_FALSE(overflow);
  CHECK(overflow.error() == SourceError::PAGE_TOO_LARGE);

  limits.maxResultBytes = SourceArena::METADATA_BYTES + 1;

  auto tooSmall = TextAnnotationSnapshot::create(keyFor("abc"), "abc", budget, limits);

  REQUIRE(tooSmall);
  CHECK(TextAnnotationBuilder::create(*tooSmall).error() == SourceError::PAGE_TOO_LARGE);
}

TEST_CASE("result pins source independently and returns all credits after last owner") {
  auto budget = rootBudget();
  const auto baseline = budget->usage().bytes;
  std::shared_ptr<const TextAnnotations> retained;

  {
    auto snapshot = snapshotFor(budget);

    retained = resultFor(snapshot);

    CHECK(budget->usage().bytes > baseline);
  }

  CHECK(retained->snapshot()->text() == "select 1");

  retained.reset();

  CHECK(budget->usage().bytes == baseline);
  CHECK(budget->usage().work == 0);
  CHECK(budget->usage().consumers == 0);
}

TEST_CASE("publication checks fresh live revision and view generation separately") {
  auto budget = rootBudget();
  auto source = snapshotFor(budget);
  auto result = resultFor(source);
  auto slot = TextAnnotationSlot::create(budget);

  REQUIRE(slot);

  auto first = slot->request(source);

  REQUIRE(first);
  REQUIRE(slot->publish(*first, source->key(), result));
  REQUIRE(slot->current(source->key()));
  CHECK(*slot->current(source->key()) == result);

  auto liveAfterOtherViewEdit = source->key();

  ++liveAfterOtherViewEdit.revision;

  CHECK(slot->publish(*first, liveAfterOtherViewEdit, result).error() == SourceError::REVISION_CHANGED);
  REQUIRE(slot->current(liveAfterOtherViewEdit));
  CHECK_FALSE(*slot->current(liveAfterOtherViewEdit));

  auto newest = slot->request(source);

  REQUIRE(newest);
  CHECK(slot->publish(*first, source->key(), result).error() == SourceError::REVISION_CHANGED);
  REQUIRE(slot->publish(*newest, source->key(), result));
}

TEST_CASE("compatible views reuse results without sharing delivery tickets or work activity") {
  auto budget = rootBudget();
  auto source = snapshotFor(budget);
  auto result = resultFor(source);
  auto left = TextAnnotationSlot::create(budget);
  auto right = TextAnnotationSlot::create(budget);

  REQUIRE(left);
  REQUIRE(right);

  auto leftTicket = left->request(source);
  auto rightTicket = right->request(source);

  REQUIRE(leftTicket);
  REQUIRE(rightTicket);
  CHECK(right->publish(*leftTicket, source->key(), result).error() == SourceError::REVISION_CHANGED);
  REQUIRE(right->publish(*rightTicket, source->key(), result));
  REQUIRE(left->retire());
  REQUIRE(right->current(source->key()));
  CHECK(*right->current(source->key()) == result);
  CHECK(result->snapshot()->text() == "select 1");
}

TEST_CASE("new intent, preparation failure and retirement remove incompatible colors") {
  auto budget = rootBudget();
  auto source = snapshotFor(budget);
  auto slot = TextAnnotationSlot::create(budget);

  REQUIRE(slot);

  auto ticket = slot->request(source);

  REQUIRE(ticket);
  REQUIRE(slot->publish(*ticket, source->key(), resultFor(source)));
  REQUIRE(slot->invalidate());
  CHECK_FALSE(*slot->current(source->key()));
  CHECK(slot->publish(*ticket, source->key(), resultFor(source)).error() == SourceError::REVISION_CHANGED);

  ticket = slot->request(source);

  REQUIRE(ticket);
  CHECK(slot->request(nullptr).error() == SourceError::INVALID_ARGUMENT);
  CHECK(slot->publish(*ticket, source->key(), resultFor(source)).error() == SourceError::REVISION_CHANGED);
  REQUIRE(slot->retire());
  REQUIRE(slot->retire());
  CHECK(slot->request(source).error() == SourceError::CLOSED);
  CHECK(slot->current(source->key()).error() == SourceError::CLOSED);
}

TEST_CASE("wrong-thread methods reject before accessing mutable slot state") {
  auto budget = rootBudget();
  auto source = snapshotFor(budget);
  auto result = resultFor(source);
  auto slot = TextAnnotationSlot::create(budget);

  REQUIRE(slot);

  auto ticket = slot->request(source);

  REQUIRE(ticket);

  std::array<SourceError, 6> errors{};

  {
    std::jthread worker([&] {
      errors[0] = slot->request(source).error();
      errors[1] = slot->takePending().error();
      errors[2] = slot->invalidate().error();
      errors[3] = slot->retire().error();
      errors[4] = slot->publish(*ticket, source->key(), result).error();
      errors[5] = slot->current(source->key()).error();
    });
  }

  for (const auto error : errors) {
    CHECK(error == SourceError::WRONG_THREAD);
  }

  REQUIRE(slot->publish(*ticket, source->key(), result));
}

TEST_CASE("one actual active lease and one replaceable newest request survive cancellation") {
  auto budget = rootBudget();
  auto source = snapshotFor(budget);
  auto slot = TextAnnotationSlot::create(budget);

  REQUIRE(slot);
  REQUIRE(slot->request(source));

  std::optional<TextAnnotationWork> active;
  auto taken = slot->takePending();

  REQUIRE(taken);

  active.emplace(std::move(*taken));

  CHECK(budget->usage().work == 1);
  CHECK_FALSE(active->stopRequested());

  TextAnnotationTicket latest;

  for (int i = 0; i != 20; ++i) {
    auto ticket = slot->request(source);

    REQUIRE(ticket);

    latest = *ticket;

    CHECK(active->stopRequested());
    CHECK(slot->takePending().error() == SourceError::WOULD_BLOCK);
    CHECK(budget->usage().work == 1);
  }

  const auto firstTicket = active->ticket();

  active.reset(); // Actual worker execution ends here; copied tickets do not retain activity.

  CHECK(budget->usage().work == 0);

  auto next = slot->takePending();

  REQUIRE(next);
  CHECK(budget->usage().work == 1);
  CHECK(slot->publish(firstTicket, source->key(), resultFor(source)).error() == SourceError::REVISION_CHANGED);
  REQUIRE(slot->publish(latest, source->key(), resultFor(source)));
}

TEST_CASE("slot retirement does not release still-running work or pin a view through result") {
  auto budget = rootBudget();
  auto source = snapshotFor(budget);
  std::optional<TextAnnotationWork> active;
  std::shared_ptr<const TextAnnotations> result = resultFor(source);

  {
    auto slot = TextAnnotationSlot::create(budget);

    REQUIRE(slot);
    REQUIRE(slot->request(source));

    auto taken = slot->takePending();

    REQUIRE(taken);

    active.emplace(std::move(*taken));
  }

  CHECK(active->stopRequested());
  CHECK(budget->usage().consumers == 0);
  CHECK(budget->usage().work == 1);

  {
    std::jthread worker([work = std::move(*active)]() mutable {
      CHECK(work.stopRequested());
    });
  }

  active.reset();

  CHECK(budget->usage().work == 0);
  CHECK(result->snapshot()->text() == "select 1");
}

TEST_CASE("allocation failures return typed errors and preserve admission and live publication") {
  auto budget = rootBudget();
  auto key = keyFor("select 1");
  const auto baseline = budget->usage().bytes;
  bool snapshotSucceeded{};

  for (std::ptrdiff_t allocation = 0; allocation < 64; ++allocation) {
    const auto snapshot = withAllocationLimit(allocation, [&] {
      return TextAnnotationSnapshot::create(key, "select 1", budget, smallLimits());
    });

    if (snapshot) {
      snapshotSucceeded = true;

      break;
    }

    CHECK(snapshot.error() == SourceError::NO_MEMORY);
    CHECK(budget->usage().bytes == baseline);
  }

  REQUIRE(snapshotSucceeded);

  auto source = snapshotFor(budget);
  auto slot = TextAnnotationSlot::create(budget);

  REQUIRE(slot);

  auto ticket = slot->request(source);

  REQUIRE(ticket);

  const auto beforeWork = budget->usage();
  const auto deniedWork = withAllocationLimit(0, [&] {
    return slot->takePending();
  });

  REQUIRE_FALSE(deniedWork);
  CHECK(deniedWork.error() == SourceError::NO_MEMORY);
  CHECK(budget->usage().bytes == beforeWork.bytes);
  CHECK(budget->usage().work == beforeWork.work);

  auto admitted = slot->takePending();

  REQUIRE(admitted); // Failed allocation retained the newest pending request.

  const auto beforeResult = budget->usage().bytes;
  bool builderSucceeded{};

  for (std::ptrdiff_t allocation = 0; allocation < 64; ++allocation) {
    const auto builder = withAllocationLimit(allocation, [&] {
      return TextAnnotationBuilder::create(source);
    });

    if (builder) {
      builderSucceeded = true;

      break;
    }

    CHECK(builder.error() == SourceError::NO_MEMORY);
    CHECK(budget->usage().bytes == beforeResult);
  }

  REQUIRE(builderSucceeded);

  auto builder = TextAnnotationBuilder::create(source);

  REQUIRE(builder);

  const auto deniedFinish = withAllocationLimit(0, [&] {
    return builder->finish({0, source->text().size(), DocumentSyntaxAccuracy::EXACT, true});
  });

  REQUIRE_FALSE(deniedFinish);
  CHECK(deniedFinish.error() == SourceError::NO_MEMORY);

  auto finished = builder->finish({0, source->text().size(), DocumentSyntaxAccuracy::EXACT, true});

  REQUIRE(finished);
  REQUIRE(slot->publish(*ticket, source->key(), *finished));
  CHECK(*slot->current(source->key()) == *finished);
}

TEST_CASE("all legal interned keys fit the advertised exact result storage capacity") {
  auto budget = rootBudget();
  auto limits = smallLimits();

  limits.maxRoles = 64;
  limits.maxRoleBytes = 64 * 17;
  limits.maxRuns = 1;
  limits.maxResultBytes = *TextAnnotationBuilder::storageBytes(limits.maxRoles, limits.maxRoleBytes, limits.maxRuns);

  auto source = TextAnnotationSnapshot::create(keyFor("x"), "x", budget, limits);

  REQUIRE(source);

  auto builder = TextAnnotationBuilder::create(*source);

  REQUIRE(builder);

  for (int index = 0; index != 64; ++index) {
    std::string key = "reader.role0000";

    key += static_cast<char>('A' + index / 26);
    key += static_cast<char>('A' + index % 26);

    REQUIRE(key.size() == 17);

    const auto role = builder->internRole(key, SemanticRole::IDENTIFIER);

    INFO("role index=", index, " error=", role ? -1 : static_cast<int>(role.error()));
    REQUIRE(role);
  }

  auto result = builder->finish({0, 1, DocumentSyntaxAccuracy::EXACT, true});

  REQUIRE(result);
  CHECK((*result)->roles().size() == 64);
  CHECK((*result)->roles().front().key == "reader.role0000AA");
}

TEST_CASE("snapshot key and text constructors fit near-ceiling string lengths") {
  auto budget = rootBudget();
  const auto baseline = budget->usage().bytes;

  for (const std::size_t length : {0U, 1U, 15U, 16U, 17U, 31U, 32U, 33U, 63U, 64U, 65U}) {
    std::string text(length, 'x');
    auto key = keyFor(text);
    const std::string field(std::max<std::size_t>(1, length), 'k');

    key.representation = field;
    key.decoding = field;
    key.language = field;
    key.options = field;
    key.backend = field;
    key.backendVersion = field;
    key.region = field;

    auto limits = smallLimits();

    limits.maxSnapshotBytes = std::max<std::size_t>(1, length);
    limits.maxKeyBytes = field.size() * 7;

    auto snapshot = TextAnnotationSnapshot::create(key, text, budget, limits);

    INFO("field length=", length);
    REQUIRE(snapshot);
    CHECK((*snapshot)->key() == key);
    CHECK((*snapshot)->text() == text);

    snapshot->reset();

    CHECK(budget->usage().bytes == baseline);
  }
}

TEST_CASE("rejected role keys leave the compact pool and existing intervals unchanged") {
  auto budget = rootBudget();
  auto limits = smallLimits();

  limits.maxRoles = 2;
  limits.maxRoleBytes = 34;
  limits.maxRuns = 1;
  limits.maxResultBytes = *TextAnnotationBuilder::storageBytes(limits.maxRoles, limits.maxRoleBytes, limits.maxRuns);

  auto source = TextAnnotationSnapshot::create(keyFor("x"), "x", budget, limits);

  REQUIRE(source);

  auto builder = TextAnnotationBuilder::create(*source);

  REQUIRE(builder);

  const auto first = builder->internRole("reader.role0000AA", SemanticRole::IDENTIFIER);

  REQUIRE(first);
  REQUIRE(builder->append({0, 1, *first}));
  CHECK(builder->internRole("reader.role0000AAA", SemanticRole::IDENTIFIER).error() == SourceError::PAGE_TOO_LARGE);
  CHECK(builder->internRole("reader.role0000AA", SemanticRole::STRING).error() == SourceError::INVALID_ARGUMENT);

  const auto second = withAllocationLimit(0, [&] {
    return builder->internRole("reader.role0000AB", SemanticRole::IDENTIFIER);
  });

  REQUIRE(second);

  auto result = builder->finish({0, 1, DocumentSyntaxAccuracy::EXACT, true});

  REQUIRE(result);
  REQUIRE((*result)->roles().size() == 2);
  CHECK((*result)->roles()[0].key == "reader.role0000AA");
  CHECK((*result)->roles()[1].key == "reader.role0000AB");
  REQUIRE((*result)->runs().size() == 1);
  CHECK((*result)->runs()[0].role == *first);
}
