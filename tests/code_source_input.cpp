// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "../src/text/code_source_input.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <doctest.h>
#include <expected>
#include <future>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace {
using namespace portals;
using portals::detail::CodeSourceBinding;
using portals::detail::CodeSourceInput;

template <class T, class E> T take(std::expected<T, E> value) {
  REQUIRE(value);

  return std::move(*value);
}

template <class F> auto worker(F &&function) {
  return std::async(std::launch::async, std::forward<F>(function)).get();
}

class SessionProvider final : public ByteDocumentProvider {
public:
  const std::string text = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
  std::size_t opens{};
  std::size_t metadataReads{};
  std::size_t ordinaryReads{};
  std::size_t reads{};
  std::size_t closes{};
  std::size_t seals{};
  std::size_t maxDestination{};
  std::size_t shortRead{std::numeric_limits<std::size_t>::max()};
  std::vector<std::uint64_t> offsets;
  std::optional<DocumentError> failure;
  std::stop_source *cancelDuringRead{};
  bool noProgress{};

  ByteDocumentCapabilities capabilities() const noexcept override {
    return {true, true, true};
  }

  std::expected<ByteDocumentMetadata, DocumentError> metadata(std::stop_token) override {
    ++metadataReads;

    return ByteDocumentMetadata{1, text.size()};
  }

  std::expected<ByteReadResult, DocumentError> read(const ByteReadCommand &, std::span<std::byte>,
                                                    std::stop_token) override {
    ++ordinaryReads;

    return std::unexpected(DocumentError{SourceError::UNSUPPORTED, {}, {}});
  }

  class Session final : public ByteDocumentReadSession {
  public:
    explicit Session(SessionProvider &owner) : owner_(owner) {
    }

    ~Session() override {
      ++owner_.closes;
    }

    ByteDocumentMetadata metadata() const noexcept override {
      return {1, owner_.text.size()};
    }

    std::expected<ByteReadResult, DocumentError> read(const ByteReadCommand &command, std::span<std::byte> destination,
                                                      std::stop_token) override {
      ++owner_.reads;
      owner_.offsets.push_back(command.offset);
      owner_.maxDestination = std::max(owner_.maxDestination, destination.size());

      if (owner_.failure) {
        return std::unexpected(*owner_.failure);
      }

      if (command.offset > owner_.text.size() || command.dataRevision != 1) {
        return std::unexpected(DocumentError{SourceError::INVALID_ARGUMENT, {}, {}});
      }

      if (owner_.noProgress) {
        return ByteReadResult{0, false};
      }

      const auto count = static_cast<std::size_t>(
        std::min<std::uint64_t>(std::min(destination.size(), owner_.shortRead), owner_.text.size() - command.offset));

      std::memcpy(destination.data(), owner_.text.data() + static_cast<std::size_t>(command.offset), count);

      if (owner_.cancelDuringRead) {
        owner_.cancelDuringRead->request_stop();
      }

      return ByteReadResult{count, command.offset + count == owner_.text.size()};
    }

    std::expected<void, DocumentError> seal(std::stop_token) override {
      ++owner_.seals;

      return {};
    }

  private:
    SessionProvider &owner_;
  };

  std::expected<std::unique_ptr<ByteDocumentReadSession>, DocumentError> openReadSession(std::stop_token) override {
    ++opens;

    return std::unique_ptr<ByteDocumentReadSession>(new Session(*this));
  }
};

struct Fixture {
  std::shared_ptr<SourceBudget> budget = take(SourceBudget::create());
  std::shared_ptr<SessionProvider> provider = std::make_shared<SessionProvider>();
  std::shared_ptr<ByteDocumentSource> source = take(ByteDocumentSource::create(provider, budget, {.maxPageBytes = 8}));

  DocumentMetadata snapshot() const {
    return {{source->stamp(), 1}, provider->text.size(), source->capabilities()};
  }
};

std::string asText(std::span<const std::byte> bytes) {
  return std::string(reinterpret_cast<const char *>(bytes.data()), bytes.size());
}
} // namespace

TEST_CASE("source input creation is cold and binding owns only one bounded cached page") {
  Fixture fixture;
  const auto baseline = fixture.budget->usage();
  auto input = take(CodeSourceInput::create(fixture.source, fixture.snapshot()));

  CHECK(fixture.provider->opens == 0);
  CHECK(fixture.provider->metadataReads == 0);
  CHECK(fixture.provider->ordinaryReads == 0);
  CHECK(fixture.provider->reads == 0);
  CHECK(input->size() == fixture.provider->text.size());
  CHECK(input->read(0, {}, {}).error() == SourceError::CLOSED);
  CHECK(fixture.budget->usage().bytes > baseline.bytes);

  worker([&] {
    auto batch = take(DocumentReadBatch::create(fixture.source));
    const auto batchUsage = fixture.budget->usage();

    {
      auto binding = take(input->bind(batch));
      std::array<std::byte, 3> first{};
      std::array<std::byte, 4> second{};

      REQUIRE(input->read(0, first, {}));
      CHECK(asText(first) == "ABC");
      CHECK(fixture.provider->reads == 1);
      REQUIRE(input->read(3, second, {}));
      CHECK(asText(second) == "DEFG");
      CHECK(fixture.provider->reads == 1);
      CHECK(fixture.budget->usage().pages == batchUsage.pages + 1);
      REQUIRE(input->read(8, second, {}));
      CHECK(asText(second) == "IJKL");
      CHECK(fixture.provider->reads == 2);
      CHECK(fixture.budget->usage().pages == batchUsage.pages + 1);
      CHECK(fixture.provider->maxDestination <= 8);
      CHECK(fixture.provider->seals == 0);
    }

    CHECK(input->read(0, {}, {}).error() == SourceError::CLOSED);
    CHECK(fixture.budget->usage().bytes == batchUsage.bytes);
    CHECK(fixture.budget->usage().pages == batchUsage.pages);
    CHECK(fixture.provider->closes == 0);
    REQUIRE(batch.seal());
    CHECK(fixture.provider->seals == 1);
  });

  CHECK(fixture.provider->closes == 1);
  input.reset();
  CHECK(fixture.budget->usage().bytes == baseline.bytes);
  CHECK(fixture.budget->usage().pages == baseline.pages);
}

TEST_CASE("source input rejects foreign binding metadata and nested borrows without I O") {
  Fixture fixture;
  auto snapshot = fixture.snapshot();

  SUBCASE("wrong revision") {
    ++snapshot.revision.dataRevision;
  }

  SUBCASE("wrong extent") {
    snapshot.byteExtent = *snapshot.byteExtent + 1;
  }

  worker([&] {
    auto batch = take(DocumentReadBatch::create(fixture.source));

    auto mismatched = take(CodeSourceInput::create(fixture.source, snapshot));

    CHECK(mismatched->bind(batch).error().code == SourceError::REVISION_CHANGED);
    CHECK(fixture.provider->reads == 0);

    auto input = take(CodeSourceInput::create(fixture.source, fixture.snapshot()));
    auto binding = take(input->bind(batch));

    CHECK(input->bind(batch).error().code == SourceError::CONTEXT_ERROR);
    CHECK_FALSE(input->failure());
    CHECK(fixture.provider->reads == 0);
  });
}

TEST_CASE("foreign source batch and snapshot namespaces are rejected") {
  Fixture first;
  Fixture second;
  auto input = take(CodeSourceInput::create(first.source, first.snapshot()));

  CHECK(CodeSourceInput::create(first.source, second.snapshot()).error().code == SourceError::STALE_SOURCE);

  worker([&] {
    auto foreign = take(DocumentReadBatch::create(second.source));

    CHECK(input->bind(foreign).error().code == SourceError::STALE_SOURCE);
    CHECK_FALSE(input->failure());
  });
}

TEST_CASE("wrong-thread read is rejected without poisoning the binding worker") {
  Fixture fixture;
  auto input = take(CodeSourceInput::create(fixture.source, fixture.snapshot()));

  worker([&] {
    auto batch = take(DocumentReadBatch::create(fixture.source));
    auto binding = take(input->bind(batch));
    const auto result = worker([&] {
      return input->read(0, {}, {});
    });

    CHECK(result.error() == SourceError::WRONG_THREAD);
    CHECK_FALSE(input->failure());

    std::array<std::byte, 1> byte{};

    REQUIRE(input->read(0, byte, {}));
    CHECK(asText(byte) == "A");
  });
}

TEST_CASE("short MORE pages advance by actual bytes instead of rereading an aligned prefix") {
  Fixture fixture;

  fixture.provider->shortRead = 3;

  auto input = take(CodeSourceInput::create(fixture.source, fixture.snapshot()));

  worker([&] {
    auto batch = take(DocumentReadBatch::create(fixture.source));
    auto binding = take(input->bind(batch));
    std::array<std::byte, 12> output{};

    REQUIRE(input->read(0, output, {}));
    CHECK(asText(output) == "ABCDEFGHIJKL");
    CHECK(fixture.provider->offsets == std::vector<std::uint64_t>{0, 3, 6, 9});
    CHECK(fixture.provider->maxDestination <= 8);
    CHECK_FALSE(input->failure());
  });
}

TEST_CASE("zero MORE page preserves NO_PROGRESS as the first binding failure") {
  Fixture fixture;

  fixture.provider->noProgress = true;

  auto input = take(CodeSourceInput::create(fixture.source, fixture.snapshot()));

  worker([&] {
    auto batch = take(DocumentReadBatch::create(fixture.source));
    auto binding = take(input->bind(batch));
    std::array<std::byte, 1> output{std::byte{99}};

    CHECK(input->read(0, output, {}).error() == SourceError::NO_PROGRESS);
    fixture.provider->noProgress = false;
    CHECK(input->read(0, output, {}).error() == SourceError::NO_PROGRESS);
    REQUIRE(input->failure());
    CHECK(input->failure()->code == SourceError::NO_PROGRESS);
    CHECK(output.front() == std::byte{99});
    CHECK(fixture.provider->reads == 1);
  });
}

TEST_CASE("native failure is retained exactly and new binding clears only the bridge failure") {
  Fixture fixture;
  const auto native = std::make_error_code(std::errc::permission_denied);

  fixture.provider->failure = DocumentError{SourceError::IO_ERROR, native, {}};

  auto input = take(CodeSourceInput::create(fixture.source, fixture.snapshot()));

  worker([&] {
    {
      auto batch = take(DocumentReadBatch::create(fixture.source));
      auto binding = take(input->bind(batch));
      std::array<std::byte, 1> output{std::byte{99}};

      CHECK(input->read(0, output, {}).error() == SourceError::IO_ERROR);
      fixture.provider->failure = DocumentError{SourceError::CALLBACK_FAILED, {}, {}};
      CHECK(input->read(0, output, {}).error() == SourceError::IO_ERROR);
      REQUIRE(input->failure());
      CHECK(input->failure()->native == native);
      CHECK(output.front() == std::byte{99});
      CHECK(fixture.provider->reads == 1);
    }

    fixture.provider->failure.reset();

    auto batch = take(DocumentReadBatch::create(fixture.source));
    auto binding = take(input->bind(batch));
    std::array<std::byte, 1> output{};

    CHECK_FALSE(input->failure());
    REQUIRE(input->read(0, output, {}));
    CHECK(asText(output) == "A");
    CHECK(fixture.provider->reads == 2);
  });
}

TEST_CASE("cancellation during read discards provider bytes and preserves its typed cause") {
  Fixture fixture;
  auto input = take(CodeSourceInput::create(fixture.source, fixture.snapshot()));

  worker([&] {
    std::stop_source cancellation;
    auto batch = take(DocumentReadBatch::create(fixture.source));
    auto binding = take(input->bind(batch));
    std::array<std::byte, 1> output{std::byte{99}};

    fixture.provider->cancelDuringRead = &cancellation;
    CHECK(input->read(0, output, cancellation.get_token()).error() == SourceError::CANCELLED);
    fixture.provider->cancelDuringRead = nullptr;
    CHECK(input->read(0, output, {}).error() == SourceError::CANCELLED);
    REQUIRE(input->failure());
    CHECK(input->failure()->code == SourceError::CANCELLED);
    CHECK(output.front() == std::byte{99});
    CHECK(fixture.provider->reads == 1);
  });
}

TEST_CASE("rebinding purges previous cached pages and binding moves retain one borrow") {
  Fixture fixture;
  auto input = take(CodeSourceInput::create(fixture.source, fixture.snapshot()));

  worker([&] {
    for (unsigned pass = 0; pass < 2; ++pass) {
      auto batch = take(DocumentReadBatch::create(fixture.source));
      const auto usage = fixture.budget->usage();

      {
        auto original = take(input->bind(batch));
        auto binding = std::move(original);
        std::array<std::byte, 1> output{};

        REQUIRE(input->read(0, output, {}));
        CHECK(fixture.provider->reads == pass + 1);
        CHECK(fixture.budget->usage().pages == usage.pages + 1);
      }

      CHECK(fixture.budget->usage().pages == usage.pages);
      CHECK(input->read(0, {}, {}).error() == SourceError::CLOSED);
    }
  });
}

TEST_CASE("factory and bound range errors remain typed without provider read") {
  Fixture fixture;
  auto snapshot = fixture.snapshot();

  snapshot.byteExtent.reset();
  CHECK(CodeSourceInput::create(fixture.source, snapshot).error().code == SourceError::UNSUPPORTED);
  snapshot = fixture.snapshot();
  snapshot.capabilities.readSessions = false;
  CHECK(CodeSourceInput::create(fixture.source, snapshot).error().code == SourceError::UNSUPPORTED);
  CHECK(CodeSourceInput::create({}, fixture.snapshot()).error().code == SourceError::INVALID_ARGUMENT);

  auto input = take(CodeSourceInput::create(fixture.source, fixture.snapshot()));

  worker([&] {
    auto batch = take(DocumentReadBatch::create(fixture.source));
    auto binding = take(input->bind(batch));
    std::array<std::byte, 1> output{std::byte{99}};

    CHECK(input->read(input->size(), output, {}).error() == SourceError::INVALID_ARGUMENT);
    CHECK(fixture.provider->reads == 0);
    CHECK(output.front() == std::byte{99});
    REQUIRE(input->failure());
    CHECK(input->failure()->code == SourceError::INVALID_ARGUMENT);
  });
}

TEST_CASE("cold factory admission failure carries budget demand and releases only its own credit") {
  Fixture fixture;
  const auto baseline = fixture.budget->usage();

  {
    auto competing = take(fixture.budget->reserve({fixture.budget->options().maxBytes - baseline.bytes, 0, 0, 0}));
    const auto rejected = CodeSourceInput::create(fixture.source, fixture.snapshot());

    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().code == SourceError::WOULD_BLOCK);
    REQUIRE(rejected.error().budgetDemand);
    CHECK(rejected.error().budgetDemand->bytes >= sizeof(CodeSourceInput));
    CHECK(fixture.provider->reads == 0);
    CHECK(fixture.provider->opens == 0);
    CHECK(fixture.budget->usage().bytes == fixture.budget->options().maxBytes);
  }

  CHECK(fixture.budget->usage().bytes == baseline.bytes);

  {
    auto input = take(CodeSourceInput::create(fixture.source, fixture.snapshot()));

    CHECK(input->size() == fixture.provider->text.size());
  }

  CHECK(fixture.budget->usage().bytes == baseline.bytes);
}
