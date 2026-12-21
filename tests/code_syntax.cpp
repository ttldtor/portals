// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/code_syntax.hpp>
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <future>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace {
using namespace portals;
constexpr std::string_view SOURCE = "immutable int answer = 42; string name = \"hi\";";
constexpr std::size_t PAGE_BYTES = 16;

template <class T, class E> T take(std::expected<T, E> value) {
  REQUIRE(value);

  return std::move(*value);
}

template <class F> auto worker(F &&function) {
  return std::async(std::launch::async, std::forward<F>(function)).get();
}

class SmallProvider final : public ByteDocumentProvider {
public:
  explicit SmallProvider(std::string value) : text(std::move(value)) {
  }

  const std::string text;
  std::size_t opens{}, closes{}, reads{}, seals{}, maxRead{};
  std::uint64_t returnedBytes{};
  std::optional<DocumentError> sealFailure;

  ByteDocumentCapabilities capabilities() const noexcept override {
    return {true, true, true};
  }

  std::expected<ByteDocumentMetadata, DocumentError> metadata(std::stop_token) override {
    return ByteDocumentMetadata{1, text.size()};
  }

  std::expected<ByteReadResult, DocumentError> read(const ByteReadCommand &, std::span<std::byte>,
                                                    std::stop_token) override {
    return std::unexpected(DocumentError{SourceError::UNSUPPORTED, {}, {}});
  }

  class Session final : public ByteDocumentReadSession {
  public:
    explicit Session(SmallProvider &owner) : owner_(owner) {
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
      owner_.maxRead = std::max(owner_.maxRead, destination.size());
      if (command.dataRevision != 1 || command.offset > owner_.text.size()) {
        return std::unexpected(DocumentError{SourceError::INVALID_ARGUMENT, {}, {}});
      }
      const auto count =
        static_cast<std::size_t>(std::min<std::uint64_t>(destination.size(), owner_.text.size() - command.offset));
      std::memcpy(destination.data(), owner_.text.data() + static_cast<std::size_t>(command.offset), count);
      owner_.returnedBytes += count;
      return ByteReadResult{count, command.offset + count == owner_.text.size()};
    }

    std::expected<void, DocumentError> seal(std::stop_token) override {
      ++owner_.seals;
      if (owner_.sealFailure) {
        return std::unexpected(*owner_.sealFailure);
      }
      return {};
    }

  private:
    SmallProvider &owner_;
  };

  std::expected<std::unique_ptr<ByteDocumentReadSession>, DocumentError> openReadSession(std::stop_token) override {
    ++opens;
    return std::unique_ptr<ByteDocumentReadSession>(new Session(*this));
  }
};

struct Fixture {
  std::shared_ptr<SourceBudget> budget = take(SourceBudget::create());
  std::shared_ptr<SmallProvider> provider;
  std::shared_ptr<ByteDocumentSource> source;

  explicit Fixture(std::string text = std::string(SOURCE))
      : provider(std::make_shared<SmallProvider>(std::move(text))),
        source(take(ByteDocumentSource::create(provider, budget, {.maxPageBytes = PAGE_BYTES}))) {
  }
};

void expectRole(std::span<const CodeSyntaxRun> runs, std::uint64_t begin, std::uint64_t length, std::string_view role) {
  for (auto position = begin; position < begin + length; ++position) {
    unsigned matches = 0;
    for (const auto &run : runs) {
      if (position >= run.sourceOffset && position - run.sourceOffset < run.sourceLength) {
        ++matches;
        CHECK(run.role == role);
      }
    }
    CHECK(matches == 1);
  }
}
} // namespace

TEST_CASE("public syntax policy and role coordinates are explicit owning-field contracts") {
  const CodeSyntaxOptions options;
  CHECK(options.language == nullptr);
  CHECK(options.decoder.hint == DocumentEncoding::UTF8);
  CHECK(options.lexerBytes == 4 * 1024 * 1024);
  CHECK(options.projectionBytes == 64 * 1024);
  CHECK(options.scratchBytes == std::uint64_t{4} * 1024 * 1024 * 1024);

  constexpr std::uint64_t LARGE_OFFSET = (std::uint64_t{1} << 32) + 7;
  const CodeSyntaxRun run{LARGE_OFFSET, 3, "syntax.keyword"};
  const CodeSyntaxProjection progress{1, LARGE_OFFSET + 3, false};
  CHECK(run.sourceOffset == LARGE_OFFSET);
  CHECK(run.sourceLength == 3);
  CHECK(progress.nextSourceOffset == LARGE_OFFSET + 3);
  CHECK_FALSE(progress.complete);

  const auto native = std::make_error_code(std::errc::permission_denied);
  const CodeSyntaxFailure failure = DocumentError{SourceError::IO_ERROR, native, {}};
  CHECK(failure.source.native == native);
  CHECK_FALSE(failure.decoding);
}

TEST_CASE("public worker artifact preserves D roles wrapper credits and independent projection tokens") {
  Fixture fixture;
  const auto baseline = fixture.budget->usage();
  CHECK(fixture.provider->opens == 0);
  CHECK(fixture.provider->reads == 0);

  worker([&] {
    std::stop_source build;
    auto document =
      take(CodeSyntaxDocument::create(fixture.source, {.language = findCodeLanguage("d")}, build.get_token()));
    const auto resident = fixture.budget->usage();
    CHECK(document->workspaceBytes() == resident.bytes - baseline.bytes);
    CHECK(document->workspaceBytes() > sizeof(CodeSyntaxDocument));
    CHECK(&document->language() == findCodeLanguage("d"));
    CHECK(document->encoding() == DocumentEncoding::UTF8);
    CHECK(document->metadata().revision == DocumentRevision{fixture.source->stamp(), 1});
    CHECK(document->metadata().byteExtent == SOURCE.size());
    CHECK(fixture.provider->seals == 1);

    build.request_stop();
    std::array<CodeSyntaxRun, 64> output{};
    const CodeSyntaxDocument &borrowed = *document;
    const auto projected = take(borrowed.project(0, SOURCE.size(), output));
    REQUIRE(projected.complete);
    CHECK(projected.nextSourceOffset == SOURCE.size());
    const auto runs = std::span(output).first(projected.produced);
    expectRole(runs, 0, 9, "syntax.keyword");
    expectRole(runs, SOURCE.find("42"), 2, "syntax.number");
    expectRole(runs, SOURCE.find("hi"), 2, "syntax.string");
    CHECK(fixture.provider->maxRead <= PAGE_BYTES);
    CHECK(fixture.provider->opens == 2);
    CHECK(fixture.provider->seals == 2);
    CHECK(document->workspaceBytes() == resident.bytes - baseline.bytes);

    const auto empty = take(document->project(0, 0, {}));
    CHECK(empty.produced == 0);
    CHECK(empty.complete);
    CHECK(fixture.provider->opens == 2);
    CHECK(fixture.provider->seals == 2);
  });

  CHECK(fixture.budget->usage().bytes == baseline.bytes);
  CHECK(fixture.budget->usage().pages == baseline.pages);
  CHECK(fixture.budget->usage().work == baseline.work);
  CHECK(fixture.provider->closes == fixture.provider->opens);
}

TEST_CASE("public factory returns no artifact for foreign profiles or impossible scratch quota") {
  Fixture fixture;
  const auto baseline = fixture.budget->usage();
  CodeSyntaxOptions options{.language = findCodeLanguage("d")};
  CodeLanguageProfile foreign{"d", "d"};
  bool foreignProfile = false;

  SUBCASE("foreign static profile spelling") {
    options.language = &foreign;
    foreignProfile = true;
  }
  SUBCASE("zero scratch quota") {
    options.scratchBytes = 0;
  }

  worker([&] {
    const auto rejected = CodeSyntaxDocument::create(fixture.source, options);
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().source.code ==
          (foreignProfile ? SourceError::INVALID_ARGUMENT : SourceError::PAGE_TOO_LARGE));
    CHECK(fixture.provider->seals == 0);
    if (foreignProfile) {
      CHECK(fixture.provider->opens == 0);
      CHECK(fixture.provider->reads == 0);
    }
  });
  CHECK(fixture.budget->usage().bytes == baseline.bytes);
  CHECK(fixture.budget->usage().pages == baseline.pages);
  CHECK(fixture.provider->closes == fixture.provider->opens);
}

TEST_CASE("public wrapper preserves exact decoder and native source failures") {
  std::string text(SOURCE);
  CodeSyntaxOptions options{.language = findCodeLanguage("d")};
  const auto native = std::make_error_code(std::errc::permission_denied);
  bool decoderFailure = false;

  SUBCASE("strict malformed input diagnostic") {
    text = "immutable ";
    text.push_back(static_cast<char>(0xff));
    options.decoder.policy = DocumentDecodePolicy::STRICT_MODE;
    decoderFailure = true;
  }
  SUBCASE("native seal cause") {
  }

  Fixture fixture(text);
  if (!decoderFailure) {
    fixture.provider->sealFailure = DocumentError{SourceError::IO_ERROR, native, {}};
  }
  const auto baseline = fixture.budget->usage();
  worker([&] {
    const auto rejected = CodeSyntaxDocument::create(fixture.source, options);
    REQUIRE_FALSE(rejected);
    if (decoderFailure) {
      CHECK(rejected.error().source.code == SourceError::INVALID_REPLY);
      REQUIRE(rejected.error().decoding);
      CHECK(rejected.error().decoding->status == DocumentDecodeStatus::MALFORMED);
      CHECK(rejected.error().decoding->errorOffset == 10);
      CHECK(rejected.error().decoding->errorLength == 1);
    } else {
      CHECK(rejected.error().source.code == SourceError::IO_ERROR);
      CHECK(rejected.error().source.native == native);
      CHECK_FALSE(rejected.error().decoding);
    }
  });
  CHECK(fixture.budget->usage().bytes == baseline.bytes);
  CHECK(fixture.budget->usage().pages == baseline.pages);
  CHECK(fixture.provider->closes == fixture.provider->opens);
}

TEST_CASE("public SQL dispatch preserves streaming modes and avoids projection raw rereads") {
  const std::string sql = "SELECT 'a\\'; SELECT 42; -- tail\n";
  Fixture fixture(sql);
  const auto baseline = fixture.budget->usage();
  CodeSyntaxOptions options{.language = findCodeLanguage("sql")};
  options.lexerBytes = 1; // Native scanners require no vendor heap allocation.
  SUBCASE("automatic PostgreSQL") {
  }
  SUBCASE("automatic MySQL with retained initial mode") {
    options.language = findCodeLanguage("mysql");
    options.sql.mysqlMode = DocumentMySqlMode::NO_BACKSLASH_ESCAPES;
  }
  SUBCASE("explicit MySQL for a generic SQL profile") {
    options.sql.language = DocumentLanguage::MYSQL_LEXICAL;
    options.sql.mysqlMode = DocumentMySqlMode::NO_BACKSLASH_ESCAPES;
  }
  worker([&] {
    auto document = take(CodeSyntaxDocument::create(fixture.source, options));
    CHECK(&document->language() == options.language);
    CHECK(fixture.provider->returnedBytes == sql.size());
    CHECK(document->workspaceBytes() == fixture.budget->usage().bytes - baseline.bytes);
    std::array<CodeSyntaxRun, 64> output{};
    const auto projection = take(document->project(0, sql.size(), output));
    REQUIRE(projection.complete);
    const auto runs = std::span(output).first(projection.produced);
    expectRole(runs, 0, 6, "syntax.keyword");
    expectRole(runs, sql.find("42"), 2, "syntax.number");
    expectRole(runs, sql.find("-- tail"), 7, "syntax.comment");
    CHECK(fixture.provider->returnedBytes == sql.size());
  });
  CHECK(fixture.budget->usage().bytes == baseline.bytes);
  CHECK(fixture.budget->usage().pages == baseline.pages);
}

TEST_CASE("public SQL dialect override rejects a different language before raw reads") {
  Fixture fixture;
  const auto baseline = fixture.budget->usage();
  CodeSyntaxOptions options{.language = findCodeLanguage("d")};
  options.sql.language = DocumentLanguage::MYSQL_LEXICAL;
  worker([&] {
    const auto rejected = CodeSyntaxDocument::create(fixture.source, options);
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().source.code == SourceError::INVALID_ARGUMENT);
  });
  CHECK(fixture.provider->returnedBytes == 0);
  CHECK(fixture.budget->usage().bytes == baseline.bytes);
}

TEST_CASE("Markdown composition reuses fenced language profiles and preserves raw codec coordinates") {
  const std::string text = "# Heading\r\n```CPP\r\nconst int n = 42;\r\n`` x\r\n``` \t\r\n"
                           "~~~python\nreturn 17\n~~~~\n```unknown\nreturn 99\n```\n";
  for (const bool utf16 : {false, true}) {
    std::string encoded;
    if (utf16) {
      encoded = "\xff\xfe";
      for (const auto c : text) {
        encoded += c;
        encoded += '\0';
      }
    } else {
      encoded = text;
    }
    Fixture fixture(encoded);
    worker([&] {
      auto artifact = take(CodeSyntaxDocument::create(fixture.source, {.language = findCodeLanguage("markdown")}));
      std::array<CodeSyntaxRun, 128> runs{};
      auto projection = take(artifact->project(0, encoded.size(), runs));
      REQUIRE(projection.complete);
      auto view = std::span(runs).first(projection.produced);
      auto check = [&](std::string_view token, std::string_view role) {
        expectRole(view, (utf16 ? 2 : 0) + text.find(token) * (utf16 ? 2 : 1), token.size() * (utf16 ? 2 : 1), role);
      };
      check("const", "syntax.keyword");
      check("42", "syntax.number");
      check("return", "syntax.keyword");
      check("17", "syntax.number");
      CHECK(fixture.provider->maxRead <= PAGE_BYTES);
    });
  }
}

TEST_CASE("Markdown fenced workspace is independent of body length and exact publication waits for seal") {
  auto resident = [](std::size_t bodyBytes) {
    Fixture fixture("```cpp\n/*" + std::string(bodyBytes, 'x') + "*/\nconst int n=42;\n```\n");
    return worker([&] {
      auto artifact = take(CodeSyntaxDocument::create(fixture.source, {.language = findCodeLanguage("markdown")}));
      std::array<CodeSyntaxRun, 8> runs{};
      const auto begin = fixture.provider->text.find("const");
      auto projection = take(artifact->project(begin, begin + 5, runs));
      expectRole(std::span(runs).first(projection.produced), begin, 5, "syntax.keyword");
      return artifact->workspaceBytes();
    });
  };
  CHECK(resident(1024 * 1024) == resident(32));
  Fixture broken("```python\nreturn 17\n```\n");
  broken.provider->sealFailure = DocumentError{SourceError::REVISION_CHANGED, {}, {}};
  worker([&] {
    auto artifact = CodeSyntaxDocument::create(broken.source, {.language = findCodeLanguage("markdown")});
    REQUIRE_FALSE(artifact);
    CHECK(artifact.error().source.code == SourceError::REVISION_CHANGED);
  });
}
