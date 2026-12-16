// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include "../src/text/code_native_syntax.hpp"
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
#include <vector>

namespace {
using namespace portals;
using portals::detail::CodeNativeSyntax;
using portals::detail::CodeNativeSyntaxOptions;
using portals::detail::CodeScratchBudget;
constexpr std::string_view SOURCE = "SELECT 42;";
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
  std::optional<DocumentError> sealFailure;
  std::optional<DocumentError> readFailure;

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
      if (owner_.readFailure) {
        return std::unexpected(*owner_.readFailure);
      }
      if (command.dataRevision != 1 || command.offset > owner_.text.size()) {
        return std::unexpected(DocumentError{SourceError::INVALID_ARGUMENT, {}, {}});
      }
      const auto count =
        static_cast<std::size_t>(std::min<std::uint64_t>(destination.size(), owner_.text.size() - command.offset));
      std::memcpy(destination.data(), owner_.text.data() + static_cast<std::size_t>(command.offset), count);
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
  std::shared_ptr<CodeScratchBudget> disk = take(CodeScratchBudget::create(1024 * 1024));
  std::shared_ptr<SmallProvider> provider;
  std::shared_ptr<ByteDocumentSource> source;

  explicit Fixture(std::string text = std::string(SOURCE), std::size_t pageBytes = PAGE_BYTES)
      : provider(std::make_shared<SmallProvider>(std::move(text))),
        source(take(ByteDocumentSource::create(provider, budget, {.maxPageBytes = pageBytes}))) {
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

std::vector<CodeSyntaxRun> projectAll(const CodeNativeSyntax &document, std::uint64_t begin, std::uint64_t end) {
  std::array<CodeSyntaxRun, 128> output{};
  const auto projection = take(document.project(begin, end, output));
  REQUIRE(projection.complete);
  CHECK(projection.nextSourceOffset == end);
  return {output.begin(), output.begin() + projection.produced};
}

std::vector<std::string_view> byteRoles(std::span<const CodeSyntaxRun> runs, std::size_t extent) {
  std::vector<std::string_view> result(extent);
  for (const auto &run : runs) {
    REQUIRE(run.sourceOffset <= extent);
    REQUIRE(run.sourceLength <= extent - run.sourceOffset);
    for (auto position = run.sourceOffset; position < run.sourceOffset + run.sourceLength; ++position) {
      CHECK(result[static_cast<std::size_t>(position)].empty());
      result[static_cast<std::size_t>(position)] = run.role;
    }
  }
  return result;
}

void appendUtf16(std::string &output, std::string_view ascii) {
  for (const auto character : ascii) {
    output.push_back(character);
    output.push_back('\0');
  }
}

std::string_view referenceRole(SemanticRole role) {
  switch (role) {
  case SemanticRole::NORMAL:
    return "syntax.normal";
  case SemanticRole::KEYWORD:
    return "syntax.keyword";
  case SemanticRole::NUMBER:
    return "syntax.number";
  case SemanticRole::STRING:
    return "syntax.string";
  case SemanticRole::COMMENT:
    return "syntax.comment";
  case SemanticRole::IDENTIFIER:
    return "syntax.identifier";
  case SemanticRole::OPERATOR:
    return "syntax.operator";
  case SemanticRole::HEADING:
    return "syntax.heading";
  case SemanticRole::MARKUP:
    return "syntax.markup";
  }
  FAIL("unknown native reference role");
  return {};
}

// Deliberately finite whole-fixture oracle, independent of the adapter's paged
// 8192-byte/256-scalar/256-run pipeline. It reuses the actual public SQL scanner.
std::vector<std::string_view> referenceRoles(std::string_view text, CodeNativeSyntaxOptions options) {
  DocumentDecoder decoder(options.decoder);
  std::vector<DecodedScalar> scalars(text.size() + 1);
  std::size_t bytes = 0, produced = 0;
  for (;;) {
    const auto decoded =
      decoder.feed(std::as_bytes(std::span(text)).subspan(bytes), bytes, true, std::span(scalars).subspan(produced));
    REQUIRE(decoded.status != DocumentDecodeStatus::MALFORMED);
    REQUIRE(decoded.status != DocumentDecodeStatus::ENCODING_UNRESOLVED);
    REQUIRE(decoded.status != DocumentDecodeStatus::INVALID_OFFSET);
    REQUIRE(decoded.status != DocumentDecodeStatus::UNSUPPORTED_POLICY);
    bytes += decoded.inputConsumed;
    produced += decoded.outputProduced;
    if (decoded.status == DocumentDecodeStatus::DONE)
      break;
    REQUIRE(decoded.inputConsumed + decoded.outputProduced != 0);
  }
  scalars.resize(produced);
  DocumentHighlighter lexer(options.highlighter, scalars.empty() ? text.size() : scalars.front().byteOffset);
  std::vector<TokenRun> output(text.size() + 1);
  std::vector<CodeSyntaxRun> runs;
  std::size_t consumed = 0;
  for (;;) {
    const auto result = lexer.feed(std::span(scalars).subspan(consumed), output, true);
    REQUIRE(result.status != DocumentHighlightStatus::INVALID_INPUT);
    REQUIRE(result.status != DocumentHighlightStatus::INVALID_CONFIGURATION);
    REQUIRE(result.status != DocumentHighlightStatus::UNSUPPORTED_PROFILE);
    REQUIRE(result.status != DocumentHighlightStatus::RESOURCE_LIMIT);
    consumed += result.inputConsumed;
    for (std::size_t index = 0; index < result.outputProduced; ++index) {
      runs.push_back({output[index].byteOffset, output[index].byteLength, referenceRole(output[index].role)});
    }
    if (result.status == DocumentHighlightStatus::DONE)
      break;
    REQUIRE(result.inputConsumed + result.outputProduced != 0);
  }
  return byteRoles(runs, text.size());
}

void checkSeamProjection(Fixture &fixture, const CodeNativeSyntaxOptions &options, std::uint64_t begin,
                         std::uint64_t end) {
  const auto expected = referenceRoles(fixture.provider->text, options);
  worker([&] {
    auto document = take(CodeNativeSyntax::create(fixture.source, fixture.disk, options));
    const auto full = projectAll(*document, begin, end);
    const auto fullRoles = byteRoles(full, fixture.provider->text.size());
    for (auto position = begin; position < end; ++position)
      CHECK(fullRoles[position] == expected[position]);
    const auto reads = fixture.provider->reads;
    std::vector<CodeSyntaxRun> resumed;
    auto cursor = begin;
    std::size_t calls = 0;
    while (cursor < end) {
      std::array<CodeSyntaxRun, 1> one{};
      const auto part = take(document->project(cursor, end, one));
      REQUIRE(part.produced == 1);
      REQUIRE(part.nextSourceOffset > cursor);
      resumed.push_back(one[0]);
      cursor = part.nextSourceOffset;
      REQUIRE(++calls <= end - begin);
    }
    CHECK(byteRoles(resumed, fixture.provider->text.size()) == fullRoles);
    CHECK(fixture.provider->reads == reads);
    CHECK(fixture.provider->maxRead <= 8192);
  });
}

struct EncodedSql {
  std::string raw;
  std::size_t bom{}, unit{1}, unicodeOffset{}, unicodeLength{}, numberOffset{};
};

EncodedSql matrixSql(DocumentEncoding encoding) {
  EncodedSql result;
  bool big = false;
  switch (encoding) {
  case DocumentEncoding::UTF8:
    result.raw.assign("\xef\xbb\xbf", 3);
    break;
  case DocumentEncoding::UTF16LE:
    result.raw.assign("\xff\xfe", 2);
    result.unit = 2;
    break;
  case DocumentEncoding::UTF16BE:
    result.raw.assign("\xfe\xff", 2);
    result.unit = 2;
    big = true;
    break;
  case DocumentEncoding::UTF32LE:
    result.raw.assign("\xff\xfe\0\0", 4);
    result.unit = 4;
    break;
  case DocumentEncoding::UTF32BE:
    result.raw.assign("\0\0\xfe\xff", 4);
    result.unit = 4;
    big = true;
    break;
  default:
    break;
  }
  result.bom = result.raw.size();
  const auto unit = [&](std::uint32_t value) {
    for (std::size_t index = 0; index < result.unit; ++index) {
      const auto shift = (big ? result.unit - index - 1 : index) * 8;
      result.raw.push_back(static_cast<char>((value >> shift) & 0xff));
    }
  };
  const auto ascii = [&](std::string_view text) {
    for (const auto value : text)
      unit(static_cast<unsigned char>(value));
  };
  ascii("SELECT '");
  result.unicodeOffset = result.raw.size();
  if (encoding == DocumentEncoding::UTF8)
    result.raw.append("\xd0\x96\xf0\x9f\x99\x82", 6);
  else if (encoding == DocumentEncoding::WINDOWS1251)
    unit(0xc6);
  else if (encoding == DocumentEncoding::WINDOWS1252)
    unit(0xe9);
  else if (result.unit == 2) {
    unit(0x416);
    unit(0xd83d);
    unit(0xde42);
  } else {
    unit(0x416);
    unit(0x1f642);
  }
  result.unicodeLength = result.raw.size() - result.unicodeOffset;
  ascii("', ");
  result.numberOffset = result.raw.size();
  ascii("42;");
  return result;
}
} // namespace

TEST_CASE("native MySQL keeps version comments and source NO_BACKSLASH_ESCAPES semantics") {
  const std::string text = "/*!40101 SET SQL_MODE='NO_BACKSLASH_ESCAPES' */;\nSELECT 'literal\\';\n# note\nSELECT 42;";
  Fixture fixture(text);
  CodeNativeSyntaxOptions options;
  options.highlighter.language = DocumentLanguage::MYSQL_LEXICAL;
  options.highlighter.workLimit = 1;
  options.decoder.workLimit = 3;
  worker([&] {
    auto document = take(CodeNativeSyntax::create(fixture.source, fixture.disk, options));
    const auto reads = fixture.provider->reads;
    const auto runs = projectAll(*document, 0, text.size());
    expectRole(runs, 0, 8, "syntax.comment");
    expectRole(runs, text.find("SET"), 3, "syntax.keyword");
    expectRole(runs, text.find("literal"), 8, "syntax.string");
    expectRole(runs, text.find("# note"), 6, "syntax.comment");
    expectRole(runs, text.rfind("SELECT"), 6, "syntax.keyword");
    expectRole(runs, text.find("42"), 2, "syntax.number");
    CHECK(fixture.provider->reads == reads);
    CHECK(fixture.provider->seals == 2);
    CHECK(fixture.provider->maxRead <= PAGE_BYTES);
  });
}

TEST_CASE("native PostgreSQL preserves dollar literals and COPY raw data through EOF draining") {
  const std::string text = "SELECT $tag$literal$tag$;\nCOPY t FROM STDIN;\nSELECT 'raw\n\\.\nSELECT 42;";
  Fixture fixture(text);
  CodeNativeSyntaxOptions options;
  options.highlighter.workLimit = 1;
  options.decoder.workLimit = 2;
  worker([&] {
    auto document = take(CodeNativeSyntax::create(fixture.source, fixture.disk, options));
    const auto reads = fixture.provider->reads;
    const auto runs = projectAll(*document, 0, text.size());
    expectRole(runs, text.find("literal"), 7, "syntax.string");
    expectRole(runs, text.find("COPY"), 4, "syntax.keyword");
    expectRole(runs, text.find("SELECT 'raw"), 11, "syntax.string");
    expectRole(runs, text.find("\\."), 2, "syntax.operator");
    expectRole(runs, text.rfind("SELECT"), 6, "syntax.keyword");
    expectRole(runs, text.find("42"), 2, "syntax.number");
    CHECK(fixture.provider->reads == reads);
    CHECK(fixture.provider->seals == 2);
  });
}

TEST_CASE("native UTF16 roles remain original bytes and omit the encoding BOM") {
  std::string text{"\xff\xfe", 2};
  appendUtf16(text, "SELECT '");
  const auto unicode = text.size();
  text.append("\x16\x04\x3d\xd8\x42\xde", 6);
  appendUtf16(text, "', ");
  const auto number = text.size();
  appendUtf16(text, "42;");
  Fixture fixture(text);
  worker([&] {
    auto document = take(CodeNativeSyntax::create(fixture.source, fixture.disk, {}));
    const auto runs = projectAll(*document, 0, text.size());
    const auto roles = byteRoles(runs, text.size());
    CHECK(document->encoding() == DocumentEncoding::UTF16LE);
    CHECK(roles[0].empty());
    CHECK(roles[1].empty());
    expectRole(runs, 2, 12, "syntax.keyword");
    expectRole(runs, unicode, 6, "syntax.string");
    expectRole(runs, number, 4, "syntax.number");
    const auto clipped = projectAll(*document, unicode + 3, unicode + 5);
    expectRole(clipped, unicode + 3, 2, "syntax.string");
  });
}

TEST_CASE("empty and BOM-only native sources finalize without offset discontinuity") {
  for (const auto text : {std::string{}, std::string{"\xef\xbb\xbf", 3}, std::string{"\xff\xfe", 2}}) {
    Fixture fixture(text);
    worker([&] {
      auto document = take(CodeNativeSyntax::create(fixture.source, fixture.disk, {}));
      const auto reads = fixture.provider->reads;
      const auto runs = projectAll(*document, 0, text.size());
      CHECK(runs.empty());
      CHECK(fixture.provider->reads == reads);
      CHECK(fixture.provider->seals == (text.empty() ? 1 : 2));
    });
    CHECK(fixture.disk->usedBytes() == 0);
  }
}

TEST_CASE("one-run native projections resume with the same qualified byte roles and no raw reads") {
  const std::string text = "SELECT 'text', 42; -- note\nSELECT 7;";
  Fixture fixture(text);
  worker([&] {
    auto document = take(CodeNativeSyntax::create(fixture.source, fixture.disk, {}));
    const auto full = projectAll(*document, 0, text.size());
    const auto expected = byteRoles(full, text.size());
    const auto reads = fixture.provider->reads;
    std::vector<CodeSyntaxRun> resumed;
    std::uint64_t cursor = 0;
    std::size_t calls = 0;
    while (cursor < text.size()) {
      std::array<CodeSyntaxRun, 1> one{};
      const auto part = take(document->project(cursor, text.size(), one));
      REQUIRE(part.produced == 1);
      REQUIRE(part.nextSourceOffset > cursor);
      resumed.push_back(one[0]);
      cursor = part.nextSourceOffset;
      ++calls;
      REQUIRE(calls <= text.size());
    }
    CHECK(byteRoles(resumed, text.size()) == expected);
    CHECK(fixture.provider->reads == reads);
  });
}

TEST_CASE("native build and projection seal failures never qualify their staged roles") {
  Fixture fixture;
  const auto native = std::make_error_code(std::errc::permission_denied);
  bool buildFailure = false;
  SUBCASE("failed build seal returns no artifact") {
    buildFailure = true;
  }
  SUBCASE("failed projection seal discards output but permits a fresh retry") {
  }
  const auto baseline = fixture.budget->usage();
  worker([&] {
    if (buildFailure) {
      fixture.provider->sealFailure = DocumentError{SourceError::IO_ERROR, native, {}};
    }
    auto created = CodeNativeSyntax::create(fixture.source, fixture.disk, {});
    if (buildFailure) {
      REQUIRE_FALSE(created);
      CHECK(created.error().source.native == native);
      return;
    }
    auto document = take(std::move(created));
    fixture.provider->sealFailure = DocumentError{SourceError::IO_ERROR, native, {}};
    std::array<CodeSyntaxRun, 64> output{};
    const auto rejected = document->project(0, SOURCE.size(), output);
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().source.native == native);
    CHECK(std::ranges::any_of(output, [](const auto &run) {
      return run.sourceLength != 0;
    }));
    output.fill({});
    fixture.provider->sealFailure.reset();
    const auto fresh = projectAll(*document, 0, SOURCE.size());
    expectRole(fresh, 0, 6, "syntax.keyword");
  });
  CHECK(fixture.disk->usedBytes() == 0);
  CHECK(fixture.budget->usage().bytes == baseline.bytes);
  CHECK(fixture.budget->usage().pages == baseline.pages);
}

TEST_CASE("native source read failure keeps its exact native cause") {
  Fixture fixture;
  const auto native = std::make_error_code(std::errc::io_error);
  fixture.provider->readFailure = DocumentError{SourceError::IO_ERROR, native, {}};
  worker([&] {
    const auto rejected = CodeNativeSyntax::create(fixture.source, fixture.disk, {});
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().source.code == SourceError::IO_ERROR);
    CHECK(rejected.error().source.native == native);
    CHECK(fixture.provider->seals == 0);
  });
}

TEST_CASE("native strict decoder failure retains the rejected raw interval") {
  std::string text = "SELECT ";
  text.push_back(static_cast<char>(0xff));
  Fixture fixture(text);
  CodeNativeSyntaxOptions options;
  options.decoder.policy = DocumentDecodePolicy::STRICT_MODE;
  worker([&] {
    const auto rejected = CodeNativeSyntax::create(fixture.source, fixture.disk, options);
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().source.code == SourceError::INVALID_REPLY);
    REQUIRE(rejected.error().decoding);
    CHECK(rejected.error().decoding->status == DocumentDecodeStatus::MALFORMED);
    CHECK(rejected.error().decoding->errorOffset == 7);
    CHECK(rejected.error().decoding->errorLength == 1);
    CHECK(fixture.provider->seals == 0);
  });
}

TEST_CASE("native artifact retires build state and ignores the old build stop token") {
  Fixture fixture;
  const auto baseline = fixture.budget->usage();
  worker([&] {
    std::stop_source build;
    auto document = take(CodeNativeSyntax::create(fixture.source, fixture.disk, {}, build.get_token()));
    const auto resident = fixture.budget->usage();
    CHECK(document->workspaceBytes() == resident.bytes - baseline.bytes);
    build.request_stop();
    const auto reads = fixture.provider->reads;
    const auto runs = projectAll(*document, 0, SOURCE.size());
    expectRole(runs, 0, 6, "syntax.keyword");
    CHECK(fixture.provider->reads == reads);
    std::stop_source projection;
    projection.request_stop();
    std::array<CodeSyntaxRun, 64> output{};
    CHECK(document->project(0, SOURCE.size(), output, projection.get_token()).error().source.code ==
          SourceError::CANCELLED);
    CHECK(projectAll(*document, 0, SOURCE.size()).size() == runs.size());
  });
  CHECK(fixture.disk->usedBytes() == 0);
  CHECK(fixture.budget->usage().bytes == baseline.bytes);
  CHECK(fixture.budget->usage().pages == baseline.pages);
  CHECK(fixture.provider->closes == fixture.provider->opens);
}

TEST_CASE("native unsupported profiles resource limits and scratch quota reject without artifacts") {
  bool scratchFailure = false;
  Fixture fixture("DELIMITER !!!");
  CodeNativeSyntaxOptions options;
  SourceError expected = SourceError::UNSUPPORTED;
  SUBCASE("unsupported profile") {
    options.highlighter.language = DocumentLanguage::MARKDOWN_SOURCE;
  }
  SUBCASE("native resource limitation") {
    options.highlighter.language = DocumentLanguage::MYSQL_LEXICAL;
    options.highlighter.maxDelimiterLength = 2;
    expected = SourceError::PAGE_TOO_LARGE;
  }
  SUBCASE("invalid decoder enum") {
    options.decoder.explicitEncoding = static_cast<DocumentEncoding>(999);
    expected = SourceError::INVALID_ARGUMENT;
  }
  SUBCASE("zero scratch quota") {
    options.highlighter.language = DocumentLanguage::MYSQL_LEXICAL;
    fixture.disk = take(CodeScratchBudget::create(0));
    expected = SourceError::PAGE_TOO_LARGE;
    scratchFailure = true;
  }
  const auto baseline = fixture.budget->usage();
  worker([&] {
    const auto rejected = CodeNativeSyntax::create(fixture.source, fixture.disk, options);
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().source.code == expected);
    CHECK(fixture.provider->seals == 0);
    if (scratchFailure) {
      CHECK(fixture.provider->reads != 0);
    }
  });
  CHECK(fixture.disk->usedBytes() == 0);
  CHECK(fixture.budget->usage().bytes == baseline.bytes);
  CHECK(fixture.budget->usage().pages == baseline.pages);
}

TEST_CASE("large MySQL and PostgreSQL tokens cross real 8KiB and 256-scalar seams") {
  for (const auto language : {DocumentLanguage::MYSQL_LEXICAL, DocumentLanguage::POSTGRESQL_LEXICAL}) {
    std::string text;
    if (language == DocumentLanguage::MYSQL_LEXICAL) {
      text = "SET SQL_MODE='NO_BACKSLASH_ESCAPES';\nSELECT '";
      text.resize(2 * 8192 - 1, 'x');
      text += "'; /* block ";
      text.resize(4 * 8192 - 1, 'y');
      text += "*/ SELECT 42;";
    } else {
      text = "SELECT $tag$";
      text.resize(2 * 8192 - 2, 'x');
      text += "$tag$; /* outer ";
      text.resize(3 * 8192 - 1, 'y');
      text += "/* inner */";
      text.resize(4 * 8192 + 37, 'z');
      text += "*/ SELECT 42;";
    }
    REQUIRE(text.size() > 32 * 1024);
    Fixture fixture(text, 8192);
    CodeNativeSyntaxOptions options;
    options.highlighter.language = language;
    checkSeamProjection(fixture, options, 0, text.size());
    CHECK(fixture.disk->usedBytes() == 0);
  }
}

TEST_CASE("large UTF16 SQL literal preserves a surrogate pair across the raw 8192 seam") {
  std::string text{"\xff\xfe", 2};
  appendUtf16(text, "SELECT '");
  while (text.size() < 8190)
    appendUtf16(text, "a");
  REQUIRE(text.size() == 8190);
  text.append("\x3d\xd8\x42\xde", 4);
  while (text.size() < 4 * 8192 + 22)
    appendUtf16(text, "b");
  appendUtf16(text, "'; SELECT 42;");
  Fixture fixture(text, 8192);
  // Clip inside both a surrogate pair and the final UTF16 code unit.
  checkSeamProjection(fixture, {}, 8191, text.size() - 1);
  CHECK(fixture.disk->usedBytes() == 0);
}

TEST_CASE("native resolved codec matrix keeps the same SQL roles in original raw coordinates") {
  for (const auto encoding :
       {DocumentEncoding::UTF8, DocumentEncoding::UTF16LE, DocumentEncoding::UTF16BE, DocumentEncoding::UTF32LE,
        DocumentEncoding::UTF32BE, DocumentEncoding::WINDOWS1251, DocumentEncoding::WINDOWS1252}) {
    CAPTURE(static_cast<int>(encoding));
    const auto sample = matrixSql(encoding);
    Fixture fixture(sample.raw);
    CodeNativeSyntaxOptions options;
    options.decoder.explicitEncoding = encoding;
    worker([&] {
      auto document = take(CodeNativeSyntax::create(fixture.source, fixture.disk, options));
      const auto runs = projectAll(*document, 0, sample.raw.size());
      CHECK(document->encoding() == encoding);
      expectRole(runs, sample.bom, 6 * sample.unit, "syntax.keyword");
      expectRole(runs, sample.unicodeOffset, sample.unicodeLength, "syntax.string");
      expectRole(runs, sample.numberOffset, 2 * sample.unit, "syntax.number");
      const auto roles = byteRoles(runs, sample.raw.size());
      for (std::size_t byte = 0; byte < sample.bom; ++byte)
        CHECK(roles[byte].empty());
      CHECK(fixture.provider->maxRead <= PAGE_BYTES);
    });
  }
}

TEST_CASE("dense native SQL roles drain the real 256-run output boundary at EOF") {
  // 129 full scalar batches. The leading plus leaves an identifier pending
  // across each boundary; final EOF must drain its extra 257th output run.
  std::string text = "+";
  for (std::size_t index = 0; index < 16511; ++index)
    text += "a+";
  text += "a";
  REQUIRE(text.size() == 129 * 256);
  Fixture fixture(text, 8192);
  const auto expected = referenceRoles(text, {});
  worker([&] {
    auto document = take(CodeNativeSyntax::create(fixture.source, fixture.disk, {}));
    std::vector<CodeSyntaxRun> output(text.size() + 1);
    const auto full = take(document->project(0, text.size(), output));
    REQUIRE(full.complete);
    CHECK(byteRoles(std::span(output).first(full.produced), text.size()) == expected);
    const auto begin = text.size() - 512;
    std::vector<CodeSyntaxRun> resumed;
    std::uint64_t cursor = begin;
    while (cursor < text.size()) {
      std::array<CodeSyntaxRun, 1> one{};
      const auto part = take(document->project(cursor, text.size(), one));
      REQUIRE(part.produced == 1);
      REQUIRE(part.nextSourceOffset > cursor);
      resumed.push_back(one[0]);
      cursor = part.nextSourceOffset;
    }
    const auto roles = byteRoles(resumed, text.size());
    for (auto byte = begin; byte < text.size(); ++byte)
      CHECK(roles[byte] == expected[byte]);
  });
}
