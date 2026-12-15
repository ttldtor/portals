// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "../src/text/code_highlight_pass.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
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
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace {
using namespace portals;
using portals::detail::CodeHighlightFailure;
using portals::detail::CodeHighlightPass;
using portals::detail::CodeHighlightPassOptions;
using portals::detail::CodeRoleRun;
using portals::detail::CodeScratchBudget;

constexpr std::string_view D_SOURCE =
  "module sample;\nimmutable int answer = 42;\nstring title = \"hello\";\n/+ note +/\n";
constexpr std::size_t PROVIDER_PAGE_BYTES = 16;

template <class T, class E> T take(std::expected<T, E> value) {
  REQUIRE(value);

  return std::move(*value);
}

template <class F> auto worker(F &&function) {
  return std::async(std::launch::async, std::forward<F>(function)).get();
}

class PassProvider final : public ByteDocumentProvider {
public:
  explicit PassProvider(std::string bytes, ByteDocumentCapabilities capabilities)
      : text(std::move(bytes)), capabilities_(capabilities) {
  }

  const std::string text;
  std::uint64_t revision{1};
  bool knownExtent{true};
  bool oversizedReply{};
  std::optional<DocumentError> readFailure;
  std::optional<DocumentError> sealFailure;
  std::stop_source *cancelDuringRead{};
  std::atomic<bool> blockNextRead{};
  std::promise<void> *readEntered{};
  std::shared_future<void> resumeRead;
  std::size_t opens{};
  std::size_t closes{};
  std::size_t rawReads{};
  std::size_t ordinaryReads{};
  std::size_t metadataReads{};
  std::size_t seals{};
  std::size_t largestRead{};

  ByteDocumentCapabilities capabilities() const noexcept override {
    return capabilities_;
  }

  ByteDocumentMetadata capturedMetadata() const noexcept {
    return {revision, knownExtent ? std::optional<std::uint64_t>(text.size()) : std::nullopt};
  }

  std::expected<ByteDocumentMetadata, DocumentError> metadata(std::stop_token) override {
    ++metadataReads;

    return capturedMetadata();
  }

  std::expected<ByteReadResult, DocumentError> read(const ByteReadCommand &, std::span<std::byte>,
                                                    std::stop_token) override {
    ++ordinaryReads;

    return std::unexpected(DocumentError{SourceError::UNSUPPORTED, {}, {}});
  }

  class Session final : public ByteDocumentReadSession {
  public:
    explicit Session(PassProvider &provider) : provider_(provider), captured_(provider.capturedMetadata()) {
    }

    ~Session() override {
      ++provider_.closes;
    }

    ByteDocumentMetadata metadata() const noexcept override {
      return captured_;
    }

    std::expected<ByteReadResult, DocumentError> read(const ByteReadCommand &command, std::span<std::byte> destination,
                                                      std::stop_token) override {
      ++provider_.rawReads;
      provider_.largestRead = std::max(provider_.largestRead, destination.size());

      if (provider_.blockNextRead.exchange(false)) {
        provider_.readEntered->set_value();
        provider_.resumeRead.wait();
      }

      if (provider_.readFailure) {
        return std::unexpected(*provider_.readFailure);
      }

      if (provider_.oversizedReply) {
        return ByteReadResult{destination.size() + 1, false};
      }

      if (command.dataRevision != captured_.dataRevision || provider_.revision != captured_.dataRevision) {
        return std::unexpected(DocumentError{SourceError::REVISION_CHANGED, {}, {}});
      }

      if (command.offset > provider_.text.size()) {
        return std::unexpected(DocumentError{SourceError::INVALID_ARGUMENT, {}, {}});
      }

      const auto count =
        static_cast<std::size_t>(std::min<std::uint64_t>(destination.size(), provider_.text.size() - command.offset));

      std::memcpy(destination.data(), provider_.text.data() + static_cast<std::size_t>(command.offset), count);

      if (provider_.cancelDuringRead) {
        provider_.cancelDuringRead->request_stop();
      }

      return ByteReadResult{count, command.offset + count == provider_.text.size()};
    }

    std::expected<void, DocumentError> seal(std::stop_token) override {
      ++provider_.seals;

      if (provider_.sealFailure) {
        return std::unexpected(*provider_.sealFailure);
      }

      if (provider_.revision != captured_.dataRevision) {
        return std::unexpected(DocumentError{SourceError::REVISION_CHANGED, {}, {}});
      }

      return {};
    }

  private:
    PassProvider &provider_;
    ByteDocumentMetadata captured_;
  };

  std::expected<std::unique_ptr<ByteDocumentReadSession>, DocumentError> openReadSession(std::stop_token) override {
    ++opens;

    return std::unique_ptr<ByteDocumentReadSession>(new Session(*this));
  }

private:
  ByteDocumentCapabilities capabilities_;
};

struct Fixture {
  std::shared_ptr<SourceBudget> budget = take(SourceBudget::create());
  std::shared_ptr<CodeScratchBudget> disk = take(CodeScratchBudget::create(4 * 1024 * 1024));
  std::shared_ptr<PassProvider> provider;
  std::shared_ptr<ByteDocumentSource> source;

  explicit Fixture(std::string text = std::string(D_SOURCE), ByteDocumentCapabilities capabilities = {true, true, true})
      : provider(std::make_shared<PassProvider>(std::move(text), capabilities)),
        source(take(ByteDocumentSource::create(provider, budget, {.maxPageBytes = PROVIDER_PAGE_BYTES}))) {
  }
};

CodeHighlightPassOptions dOptions() {
  return {.language = findCodeLanguage("d")};
}

std::vector<CodeRoleRun> projectAll(CodeHighlightPass &pass, std::uint64_t begin, std::uint64_t end) {
  std::array<CodeRoleRun, 128> output{};
  const auto projected = take(pass.project(begin, end, output));

  REQUIRE(projected.complete);
  CHECK(projected.nextSourceOffset == end);
  REQUIRE(projected.produced <= output.size());

  return {output.begin(), output.begin() + projected.produced};
}

void expectRole(std::span<const CodeRoleRun> runs, std::uint64_t begin, std::uint64_t length,
                std::string_view expected) {
  for (auto position = begin; position < begin + length; ++position) {
    unsigned matches = 0;

    for (const auto &run : runs) {
      if (position >= run.sourceOffset && position - run.sourceOffset < run.sourceLength) {
        ++matches;

        CHECK(run.role == expected);
      }
    }

    CHECK(matches == 1);
  }
}

void expectDSourceRoles(std::span<const CodeRoleRun> runs) {
  expectRole(runs, D_SOURCE.find("module"), 6, "syntax.keyword");
  expectRole(runs, D_SOURCE.find("immutable"), 9, "syntax.keyword");
  expectRole(runs, D_SOURCE.find("42"), 2, "syntax.number");
  expectRole(runs, D_SOURCE.find("hello"), 5, "syntax.string");
  expectRole(runs, D_SOURCE.find("note"), 4, "syntax.comment");
}

void appendAsciiUtf16(std::string &output, std::string_view ascii) {
  for (const auto character : ascii) {
    output.push_back(character);
    output.push_back('\0');
  }
}

std::vector<std::string_view> byteRoles(std::span<const CodeRoleRun> runs, std::size_t extent) {
  std::vector<std::string_view> roles(extent);

  for (const auto &run : runs) {
    REQUIRE(run.sourceLength != 0);
    REQUIRE(run.sourceOffset <= extent);
    REQUIRE(run.sourceLength <= extent - run.sourceOffset);

    for (auto offset = run.sourceOffset; offset < run.sourceOffset + run.sourceLength; ++offset) {
      CHECK(roles[static_cast<std::size_t>(offset)].empty());
      roles[static_cast<std::size_t>(offset)] = run.role;
    }
  }

  return roles;
}
} // namespace

TEST_CASE("sealed generic D pass projects real keywords literals and comments in bounded raw windows") {
  Fixture fixture;
  const auto baseline = fixture.budget->usage();

  CHECK(fixture.provider->opens == 0);
  CHECK(fixture.provider->rawReads == 0);
  worker([&] {
    auto pass = take(CodeHighlightPass::create(fixture.source, fixture.disk, dOptions()));

    CHECK(pass->language().name == "d");
    CHECK(pass->encoding() == DocumentEncoding::UTF8);
    CHECK(pass->metadata().revision == DocumentRevision{fixture.source->stamp(), 1});
    CHECK(pass->metadata().byteExtent == D_SOURCE.size());
    CHECK(fixture.provider->opens == 1);
    CHECK(fixture.provider->seals == 1);

    const auto runs = projectAll(*pass, 0, D_SOURCE.size());

    expectDSourceRoles(runs);

    const auto roles = byteRoles(runs, D_SOURCE.size());

    CHECK(std::ranges::all_of(roles, [](std::string_view role) {
      return !role.empty();
    }));
    CHECK(fixture.provider->opens == 2);
    CHECK(fixture.provider->seals == 2);
    CHECK(fixture.provider->ordinaryReads == 0);
    CHECK(fixture.provider->metadataReads == 0);
    CHECK(fixture.provider->largestRead <= PROVIDER_PAGE_BYTES);
  });

  CHECK(fixture.disk->usedBytes() == 0);
  CHECK(fixture.budget->usage().bytes == baseline.bytes);
  CHECK(fixture.budget->usage().pages == baseline.pages);
  CHECK(fixture.budget->usage().work == baseline.work);
  CHECK(fixture.provider->closes == fixture.provider->opens);
}

TEST_CASE("UTF16 BOM and Unicode syntax runs keep original raw byte intervals") {
  std::string encoded{"\xff\xfe", 2};

  appendAsciiUtf16(encoded, "immutable int answer = 42;\nstring title = \"");

  const auto unicodeOffset = encoded.size();

  encoded.append("\x16\x04\x3d\xd8\x42\xde", 6); // U+0416 and U+1F642.
  appendAsciiUtf16(encoded, "\";\n");

  Fixture fixture(encoded);

  worker([&] {
    auto pass = take(CodeHighlightPass::create(fixture.source, fixture.disk, dOptions()));
    const auto runs = projectAll(*pass, 0, encoded.size());

    CHECK(pass->encoding() == DocumentEncoding::UTF16LE);
    expectRole(runs, 2, 18, "syntax.keyword");
    expectRole(runs, 2 + 2 * std::string_view("immutable int answer = ").size(), 4, "syntax.number");
    expectRole(runs, unicodeOffset, 6, "syntax.string");

    const auto roles = byteRoles(runs, encoded.size());

    CHECK(roles[0].empty());
    CHECK(roles[1].empty());
    CHECK(std::ranges::all_of(std::span(roles).subspan(2), [](std::string_view role) {
      return !role.empty();
    }));
    CHECK(fixture.provider->seals == 2);
    CHECK(fixture.provider->largestRead <= PROVIDER_PAGE_BYTES);
  });
}

TEST_CASE("one-run projection resumptions reproduce the complete per-byte role map") {
  Fixture fixture;

  worker([&] {
    auto pass = take(CodeHighlightPass::create(fixture.source, fixture.disk, dOptions()));
    const auto full = projectAll(*pass, 0, D_SOURCE.size());
    const auto expected = byteRoles(full, D_SOURCE.size());
    std::vector<CodeRoleRun> resumed;
    std::uint64_t cursor = 0;
    std::size_t calls = 0;

    while (cursor < D_SOURCE.size()) {
      std::array<CodeRoleRun, 1> one{};
      const auto part = take(pass->project(cursor, D_SOURCE.size(), one));

      REQUIRE(part.produced == 1);
      REQUIRE(part.nextSourceOffset > cursor);
      REQUIRE(part.nextSourceOffset <= D_SOURCE.size());
      CHECK(part.complete == (part.nextSourceOffset == D_SOURCE.size()));
      resumed.push_back(one[0]);
      cursor = part.nextSourceOffset;
      ++calls;
      REQUIRE(calls <= D_SOURCE.size());
    }

    CHECK(byteRoles(resumed, D_SOURCE.size()) == expected);
    CHECK(fixture.provider->seals == calls + 2);
    CHECK(fixture.provider->opens == calls + 2);
  });
}

TEST_CASE("failed build sealing never returns an exact artifact and retires all staged storage") {
  Fixture fixture;
  const auto native = std::make_error_code(std::errc::permission_denied);
  const auto baseline = fixture.budget->usage();

  fixture.provider->sealFailure = DocumentError{SourceError::IO_ERROR, native, {}};

  worker([&] {
    const auto rejected = CodeHighlightPass::create(fixture.source, fixture.disk, dOptions());

    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().source.code == SourceError::IO_ERROR);
    CHECK(rejected.error().source.native == native);
    CHECK(fixture.provider->seals == 1);
    CHECK(fixture.provider->rawReads != 0);
  });

  CHECK(fixture.disk->usedBytes() == 0);
  CHECK(fixture.budget->usage().bytes == baseline.bytes);
  CHECK(fixture.budget->usage().pages == baseline.pages);
  CHECK(fixture.provider->closes == fixture.provider->opens);
}

TEST_CASE("projection rejects a changed source revision before reading or publishing roles") {
  Fixture fixture(std::string(D_SOURCE), {true, false, true});

  worker([&] {
    auto pass = take(CodeHighlightPass::create(fixture.source, fixture.disk, dOptions()));
    const auto reads = fixture.provider->rawReads;
    const auto seals = fixture.provider->seals;
    std::array<CodeRoleRun, 32> output{};

    ++fixture.provider->revision;

    const auto rejected = pass->project(0, D_SOURCE.size(), output);

    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().source.code == SourceError::REVISION_CHANGED);
    CHECK(fixture.provider->rawReads == reads);
    CHECK(fixture.provider->seals == seals);
    CHECK(output[0].sourceLength == 0);
  });
}

TEST_CASE("cancelled projection can reuse its completed artifact for a fresh independent request") {
  Fixture fixture;

  worker([&] {
    auto pass = take(CodeHighlightPass::create(fixture.source, fixture.disk, dOptions()));
    const auto seals = fixture.provider->seals;
    const auto disk = fixture.disk->usedBytes();
    std::stop_source cancellation;
    std::array<CodeRoleRun, 32> output{};

    fixture.provider->cancelDuringRead = &cancellation;

    const auto cancelled = pass->project(0, D_SOURCE.size(), output, cancellation.get_token());

    REQUIRE_FALSE(cancelled);
    CHECK(cancelled.error().source.code == SourceError::CANCELLED);
    CHECK(fixture.provider->seals == seals);
    CHECK(output[0].sourceLength == 0);
    fixture.provider->cancelDuringRead = nullptr;

    const auto fresh = projectAll(*pass, 0, D_SOURCE.size());

    expectDSourceRoles(fresh);
    CHECK(fixture.provider->seals == seals + 1);
    CHECK(fixture.disk->usedBytes() == disk);
  });
}

TEST_CASE("stopping the completed build token does not cancel later artifact projection") {
  Fixture fixture;

  worker([&] {
    std::stop_source build;
    auto pass = take(CodeHighlightPass::create(fixture.source, fixture.disk, dOptions(), build.get_token()));

    build.request_stop();

    const auto runs = projectAll(*pass, 0, D_SOURCE.size());

    expectDSourceRoles(runs);
    CHECK(fixture.provider->seals == 2);
  });
}

TEST_CASE("strict malformed input preserves the original decoder diagnostic") {
  std::string text = "immutable ";

  text.push_back(static_cast<char>(0xff));
  text.push_back('\n');

  Fixture fixture(text);
  auto options = dOptions();

  options.decoder.policy = DocumentDecodePolicy::STRICT_MODE;

  worker([&] {
    const auto rejected = CodeHighlightPass::create(fixture.source, fixture.disk, options);

    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().source.code == SourceError::INVALID_REPLY);
    REQUIRE(rejected.error().decoding);
    CHECK(rejected.error().decoding->status == DocumentDecodeStatus::MALFORMED);
    CHECK(rejected.error().decoding->errorOffset == 10);
    CHECK(rejected.error().decoding->errorLength == 1);
    CHECK(fixture.provider->seals == 0);
  });
}

TEST_CASE("invalid projection ranges do no source I O and do not poison the artifact") {
  Fixture fixture;
  auto options = dOptions();

  options.projectionBytes = 8;

  worker([&] {
    auto pass = take(CodeHighlightPass::create(fixture.source, fixture.disk, options));
    const auto opens = fixture.provider->opens;
    const auto reads = fixture.provider->rawReads;
    std::array<CodeRoleRun, 8> output{};

    CHECK(pass->project(2, 1, output).error().source.code == SourceError::INVALID_ARGUMENT);
    CHECK(pass->project(0, D_SOURCE.size() + 1, output).error().source.code == SourceError::INVALID_ARGUMENT);
    CHECK(pass->project(0, D_SOURCE.size(), output).error().source.code == SourceError::INVALID_ARGUMENT);
    CHECK(pass->project(0, 1, {}).error().source.code == SourceError::INVALID_ARGUMENT);
    CHECK(fixture.provider->opens == opens);
    CHECK(fixture.provider->rawReads == reads);

    const auto fresh = projectAll(*pass, 0, 6);

    expectRole(fresh, 0, 6, "syntax.keyword");
  });
}

TEST_CASE("known extent read-session and provider reply requirements remain typed") {
  ByteDocumentCapabilities capabilities{true, true, true};
  bool knownExtent = true;
  bool oversized = false;

  SUBCASE("unknown extent") {
    knownExtent = false;
  }

  SUBCASE("no read sessions") {
    capabilities.readSessions = false;
  }

  SUBCASE("no random access") {
    capabilities.seekable = false;
  }

  SUBCASE("oversized raw reply") {
    oversized = true;
  }

  Fixture fixture(std::string(D_SOURCE), capabilities);

  fixture.provider->knownExtent = knownExtent;
  fixture.provider->oversizedReply = oversized;

  worker([&] {
    const auto rejected = CodeHighlightPass::create(fixture.source, fixture.disk, dOptions());

    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().source.code == (oversized ? SourceError::INVALID_REPLY : SourceError::UNSUPPORTED));
    CHECK(fixture.provider->seals == 0);

    if (!oversized) {
      CHECK(fixture.provider->rawReads == 0);
    }
  });
}

TEST_CASE("pre-cancelled and foreign profile requests reject before provider I O") {
  Fixture fixture;
  auto options = dOptions();
  CodeLanguageProfile foreign{"d", "d"};
  std::stop_source cancellation;

  SUBCASE("pre-cancelled") {
    cancellation.request_stop();
  }

  SUBCASE("foreign profile with equal spelling") {
    options.language = &foreign;
  }

  worker([&] {
    const auto rejected = CodeHighlightPass::create(fixture.source, fixture.disk, options, cancellation.get_token());

    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().source.code ==
          (cancellation.stop_requested() ? SourceError::CANCELLED : SourceError::INVALID_ARGUMENT));
    CHECK(fixture.provider->opens == 0);
    CHECK(fixture.provider->rawReads == 0);
  });
}

TEST_CASE("an impossible tiny lexer workspace rejects before any raw source pass") {
  Fixture fixture;
  auto options = dOptions();

  options.lexerBytes = 64;

  worker([&] {
    const auto rejected = CodeHighlightPass::create(fixture.source, fixture.disk, options);

    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().source.code == SourceError::PAGE_TOO_LARGE);
    CHECK(fixture.provider->rawReads == 0);
    CHECK(fixture.provider->seals == 0);
  });
}

TEST_CASE("projection seal failure invalidates mutated output and a fresh request can retry") {
  Fixture fixture;
  const auto native = std::make_error_code(std::errc::permission_denied);

  worker([&] {
    auto pass = take(CodeHighlightPass::create(fixture.source, fixture.disk, dOptions()));
    const auto resident = fixture.budget->usage();
    const auto disk = fixture.disk->usedBytes();
    std::array<CodeRoleRun, 128> provisional{};

    fixture.provider->sealFailure = DocumentError{SourceError::IO_ERROR, native, {}};

    const auto rejected = pass->project(0, D_SOURCE.size(), provisional);

    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().source.code == SourceError::IO_ERROR);
    CHECK(rejected.error().source.native == native);
    CHECK(std::ranges::any_of(provisional, [](const CodeRoleRun &run) {
      return run.sourceLength != 0;
    }));
    CHECK(fixture.provider->seals == 2);
    CHECK(fixture.budget->usage().bytes == resident.bytes);
    CHECK(fixture.budget->usage().pages == resident.pages);
    CHECK(fixture.disk->usedBytes() == disk);

    // The failed prefix has no qualified length and is discarded in its entirety.
    provisional.fill({});
    fixture.provider->sealFailure.reset();

    const auto fresh = projectAll(*pass, 0, D_SOURCE.size());

    expectDSourceRoles(fresh);
    CHECK(fixture.provider->seals == 3);
    CHECK(fixture.provider->opens == 3);
  });
}

TEST_CASE("partial raw surrogate ranges and one-run resumes cross several scalar batches") {
  constexpr std::size_t LONG_BODY_SCALARS = 400;
  std::string encoded{"\xff\xfe", 2};

  appendAsciiUtf16(encoded, "immutable string text = \"");

  const auto firstSmile = encoded.size();

  encoded.append("\x3d\xd8\x42\xde", 4);
  appendAsciiUtf16(encoded, std::string(LONG_BODY_SCALARS, 'a'));
  appendAsciiUtf16(encoded, "\"; immutable int y = 42; /+ tail ");

  const auto lastSmile = encoded.size();

  encoded.append("\x3d\xd8\x42\xde", 4);
  appendAsciiUtf16(encoded, " +/");

  const auto begin = firstSmile + 1;
  const auto end = lastSmile + 3;
  Fixture fixture(encoded);

  worker([&] {
    auto pass = take(CodeHighlightPass::create(fixture.source, fixture.disk, dOptions()));
    const auto full = projectAll(*pass, begin, end);
    const auto expected = byteRoles(full, encoded.size());

    expectRole(full, begin, 3, "syntax.string");
    expectRole(full, lastSmile, 3, "syntax.comment");
    CHECK(expected[begin - 1].empty());
    CHECK(expected[end].empty());
    CHECK(std::ranges::all_of(std::span(expected).subspan(begin, end - begin), [](std::string_view role) {
      return !role.empty();
    }));

    std::vector<CodeRoleRun> resumed;
    auto cursor = static_cast<std::uint64_t>(begin);
    std::size_t calls = 0;

    while (cursor < end) {
      std::array<CodeRoleRun, 1> one{};
      const auto part = take(pass->project(cursor, end, one));

      REQUIRE(part.produced == 1);
      REQUIRE(part.nextSourceOffset > cursor);
      REQUIRE(part.nextSourceOffset <= end);
      resumed.push_back(one[0]);
      cursor = part.nextSourceOffset;
      ++calls;
      REQUIRE(calls <= end - begin);
    }

    CHECK(calls > 2);
    CHECK(byteRoles(resumed, encoded.size()) == expected);
    CHECK(fixture.provider->largestRead <= PROVIDER_PAGE_BYTES);
  });
}

TEST_CASE("concurrent projection returns WOULD_BLOCK without entering the source provider") {
  Fixture fixture;

  worker([&] {
    auto pass = take(CodeHighlightPass::create(fixture.source, fixture.disk, dOptions()));
    std::promise<void> entered;
    std::promise<void> resume;
    auto enteredFuture = entered.get_future();

    fixture.provider->readEntered = &entered;
    fixture.provider->resumeRead = resume.get_future().share();
    fixture.provider->blockNextRead.store(true);

    auto first = std::async(std::launch::async, [&] {
      std::array<CodeRoleRun, 128> output{};

      return pass->project(0, D_SOURCE.size(), output);
    });

    const auto began = enteredFuture.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
    auto second = std::async(std::launch::async, [&] {
      std::array<CodeRoleRun, 128> output{};

      return pass->project(0, D_SOURCE.size(), output);
    });
    const auto returnedWhileBlocked = second.wait_for(std::chrono::seconds(5)) == std::future_status::ready;

    // Unconditionally release our own fixture before any fatal assertion/get;
    // even a broken exclusive-borrow implementation must not strand a worker.
    resume.set_value();

    const auto refused = second.get();
    const auto completed = first.get();

    CHECK(began);
    CHECK(returnedWhileBlocked);
    REQUIRE_FALSE(refused);
    CHECK(refused.error().source.code == SourceError::WOULD_BLOCK);
    REQUIRE(completed);
    CHECK(completed->complete);
    CHECK(fixture.provider->opens == 2);
    CHECK(fixture.provider->seals == 2);
    fixture.provider->readEntered = nullptr;
    fixture.provider->resumeRead = {};
  });
}

TEST_CASE("scratch quota refusal after completed decoding unwinds every staged owner") {
  // This single-line source needs exactly one 16-byte map and one 16-byte line
  // record. The first lexical style descriptor cannot join their shared quota.
  Fixture fixture("immutable int answer = 42;");

  fixture.disk = take(CodeScratchBudget::create(32));

  const auto baseline = fixture.budget->usage();

  worker([&] {
    const auto rejected = CodeHighlightPass::create(fixture.source, fixture.disk, dOptions());

    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().source.code == SourceError::WOULD_BLOCK);
    CHECK(fixture.provider->rawReads >= 2);
    CHECK(fixture.provider->seals == 0);
    CHECK(fixture.provider->largestRead <= PROVIDER_PAGE_BYTES);
  });

  CHECK(fixture.disk->usedBytes() == 0);
  CHECK(fixture.budget->usage().bytes == baseline.bytes);
  CHECK(fixture.budget->usage().pages == baseline.pages);
  CHECK(fixture.budget->usage().work == baseline.work);
  CHECK(fixture.provider->closes == fixture.provider->opens);
}
