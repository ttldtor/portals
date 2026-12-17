// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <doctest.h>

#include <portals/document_encoding.hpp>
#include <portals/document_highlight.hpp>
#include <portals/text_annotation_scan.hpp>

#include <array>
#include <optional>
#include <string>
#include <vector>

using namespace portals;

namespace {

constexpr std::size_t MAX_TEST_TURNS = 100000;

std::shared_ptr<SourceBudget> rootBudget() {
  auto budget = SourceBudget::create();

  REQUIRE(budget);

  return *budget;
}

TextAnnotationKey keyFor(std::string_view text, TextAnnotationScanOptions options = {}) {
  const auto resource = ModelResource::create();

  REQUIRE(resource);

  TextAnnotationKey key;

  key.resource = *resource;
  key.session = resource->identity;
  key.revision = 1;
  key.sourceLength = text.size();

  REQUIRE(TextAnnotationScan::qualify(key, options));

  return key;
}

std::shared_ptr<const TextAnnotationSnapshot> snapshotFor(std::string_view text, TextAnnotationScanOptions options = {},
                                                          TextAnnotationLimits limits = {}) {
  limits.maxRoles = 9;
  limits.maxRoleBytes = 256;
  limits.maxRuns = 1024;
  limits.maxResultBytes = *TextAnnotationBuilder::storageBytes(limits.maxRoles, limits.maxRoleBytes, limits.maxRuns);

  auto snapshot = TextAnnotationSnapshot::create(keyFor(text, options), text, rootBudget(), limits);

  REQUIRE(snapshot);

  return *snapshot;
}

std::shared_ptr<const TextAnnotations> scanAll(std::shared_ptr<const TextAnnotationSnapshot> snapshot,
                                               TextAnnotationScanOptions options = {}) {
  auto scan = TextAnnotationScan::create(snapshot, options);

  REQUIRE(scan);
  CHECK(scan->result().error() == SourceError::WOULD_BLOCK);

  for (std::size_t turn = 0; turn < MAX_TEST_TURNS; ++turn) {
    auto progress = scan->advance();

    INFO("turn=", turn, " error=", progress ? -1 : static_cast<int>(progress.error()));
    REQUIRE(progress);
    CHECK(progress->inputBytesConsumed <= options.inputBytesPerTurn);
    CHECK(progress->scalarsConsumed <= options.scalarsPerTurn);
    CHECK(progress->runsProduced <= options.runsPerTurn);

    if (progress->status == DocumentHighlightStatus::DONE) {
      auto result = scan->result();

      REQUIRE(result);
      CHECK(scan->advance()->status == DocumentHighlightStatus::DONE);

      return *result;
    }

    CHECK(scan->result().error() == SourceError::WOULD_BLOCK);
  }

  FAIL("finite scan did not finish within deterministic test-turn bound");

  return {};
}

std::vector<std::optional<SemanticRole>> projected(const TextAnnotations &result) {
  std::vector<std::optional<SemanticRole>> roles(result.snapshot()->text().size());

  for (const auto run : result.runs()) {
    for (auto i = run.byteOffset; i < run.byteOffset + run.byteLength; ++i) {
      roles[static_cast<std::size_t>(i)] = result.roles()[run.role].fallback;
    }
  }

  return roles;
}

std::vector<std::optional<SemanticRole>> reference(std::string_view text, DocumentHighlighterOptions options) {
  DocumentDecoder decoder(
    {DocumentEncoding::UTF8, DocumentEncoding::UNRESOLVED, DocumentDecodePolicy::STRICT_MODE, text.size() + 1});
  std::vector<DecodedScalar> input(text.size() + 1);
  const auto decoded = decoder.feed(std::as_bytes(std::span(text.data(), text.size())), 0, true, input);

  REQUIRE(decoded.status == DocumentDecodeStatus::DONE);

  input.resize(decoded.outputProduced);

  DocumentHighlighter scanner(options, decoder.bomLength());
  std::array<TokenRun, 128> runs;
  std::vector<std::optional<SemanticRole>> roles(text.size());
  std::size_t offset{};

  for (std::size_t turn = 0; turn < MAX_TEST_TURNS; ++turn) {
    auto progress = scanner.feed(std::span(input).subspan(offset), runs, true);

    offset += progress.inputConsumed;

    for (std::size_t j = 0; j < progress.outputProduced; ++j) {
      for (auto i = runs[j].byteOffset; i < runs[j].byteOffset + runs[j].byteLength; ++i) {
        roles[static_cast<std::size_t>(i)] = runs[j].role;
      }
    }

    if (progress.status == DocumentHighlightStatus::DONE) {
      return roles;
    }
  }

  FAIL("reference scanner did not drain");

  return roles;
}

} // namespace

TEST_CASE("bounded adapter equals fresh existing scanner across profile and chunk boundaries") {
  const std::array profiles = {DocumentLanguage::PLAIN, DocumentLanguage::POSTGRESQL_LEXICAL,
                               DocumentLanguage::MYSQL_LEXICAL, DocumentLanguage::MARKDOWN_SOURCE};
  const std::array<std::string_view, 4> corpus = {
    "SELECT x, 100_000 FROM t WHERE name='caf\xc3\xa9'; -- tail\r\n", "/* comment */ SELECT $$unclosed body",
    "# Heading\r\n```cpp\r\nint x;\r\n```\r\n**end**", "a\xcc\x81 \xf0\x9f\x98\x80\nSELECT"};

  for (const auto profile : profiles) {
    for (const auto text : corpus) {
      for (const std::size_t chunk : {1U, 2U, 7U, 4096U}) {
        INFO("profile=", static_cast<int>(profile), " chunk=", chunk, " source=", text);
        TextAnnotationScanOptions options;

        options.highlighter.language = profile;
        options.highlighter.workLimit = 3;
        options.inputBytesPerTurn = chunk;
        options.scalarsPerTurn = 3;
        options.runsPerTurn = 2;

        auto source = snapshotFor(text, options);
        auto result = scanAll(source, options);

        REQUIRE(result);
        CHECK(projected(*result) == reference(text, options.highlighter));
        CHECK(result->coverage().accuracy == DocumentSyntaxAccuracy::EXACT);
        CHECK(result->coverage().completed);
        CHECK(result->coverage().byteLength == text.size());
      }
    }
  }
}

TEST_CASE("empty source and UTF-8 BOM preserve original coverage and byte offsets") {
  for (const std::string_view text : {"", "\xef\xbb\xbf", "\xef\xbb\xbfSELECT 1"}) {
    TextAnnotationScanOptions options;

    options.highlighter.language = DocumentLanguage::POSTGRESQL_LEXICAL;
    options.inputBytesPerTurn = 1;
    options.scalarsPerTurn = 1;
    options.runsPerTurn = 1;

    auto result = scanAll(snapshotFor(text, options), options);

    REQUIRE(result);
    CHECK(result->snapshot()->text() == text);
    CHECK(result->coverage().byteOffset == 0);
    CHECK(result->coverage().byteLength == text.size());
    CHECK(projected(*result) == reference(text, options.highlighter));

    if (text.starts_with("\xef\xbb\xbf")) {
      for (const auto run : result->runs()) {
        CHECK(run.byteOffset >= 3);
      }
    }
  }
}

TEST_CASE("output backpressure and EOF drain never expose unfinished exact results") {
  TextAnnotationScanOptions options;

  options.highlighter.language = DocumentLanguage::POSTGRESQL_LEXICAL;
  options.runsPerTurn = 1;

  const auto source = snapshotFor("SELECT 1+2+'unterminated", options);
  auto scan = TextAnnotationScan::create(source, options);

  REQUIRE(scan);

  bool sawOutputFull{};
  bool completed{};

  for (std::size_t turn = 0; turn < MAX_TEST_TURNS; ++turn) {
    const auto progress = scan->advance();

    REQUIRE(progress);

    sawOutputFull |= progress->status == DocumentHighlightStatus::OUTPUT_FULL;

    if (progress->status == DocumentHighlightStatus::DONE) {
      completed = true;

      break;
    }

    CHECK(scan->result().error() == SourceError::WOULD_BLOCK);
  }

  CHECK(completed);
  CHECK(sawOutputFull);
  REQUIRE(scan->result());
  CHECK(projected(**scan->result()) == reference(source->text(), options.highlighter));
}

TEST_CASE("factory checks actual backend profile options decoding and representation") {
  auto budget = rootBudget();
  auto key = keyFor("SELECT 1");

  for (const int mismatch : {0, 1, 2, 3, 4}) {
    auto contradictory = key;

    if (mismatch == 0) {
      contradictory.language = "kotlin";
    } else if (mismatch == 1) {
      contradictory.options = "different";
    } else if (mismatch == 2) {
      contradictory.backendVersion = "999";
    } else if (mismatch == 3) {
      contradictory.decoding = "utf8-replace";
    } else {
      contradictory.backend = "reader.lexilla";
    }

    auto snapshot = TextAnnotationSnapshot::create(contradictory, "SELECT 1", budget);

    REQUIRE(snapshot);
    CHECK(TextAnnotationScan::create(*snapshot).error() == SourceError::INVALID_ARGUMENT);
  }

  key = keyFor("a\r\nb");
  key.representation = "canonical-lf";

  auto noncanonical = TextAnnotationSnapshot::create(key, "a\r\nb", budget);

  REQUIRE(noncanonical);
  CHECK(TextAnnotationScan::create(*noncanonical).error() == SourceError::INVALID_ARGUMENT);

  key.representation = "reader-logical";
  const auto unchanged = key;

  CHECK(TextAnnotationScan::qualify(key).error() == SourceError::INVALID_ARGUMENT);
  CHECK(key == unchanged);
}

TEST_CASE("cancellation is sticky and preserves readable source without partial publication") {
  TextAnnotationScanOptions options;

  options.highlighter.language = DocumentLanguage::POSTGRESQL_LEXICAL;
  options.inputBytesPerTurn = 1;

  auto source = snapshotFor("SELECT 1 FROM t;", options);
  auto scan = TextAnnotationScan::create(source, options);

  REQUIRE(scan);
  REQUIRE(scan->advance());

  std::stop_source cancellation;

  cancellation.request_stop();

  CHECK(scan->advance(cancellation.get_token()).error() == SourceError::CANCELLED);
  CHECK(scan->advance().error() == SourceError::CANCELLED);
  CHECK(scan->result().error() == SourceError::CANCELLED);
  CHECK(source->text() == "SELECT 1 FROM t;");
}

TEST_CASE("workspace and run limits fail explicitly without exact results") {
  TextAnnotationScanOptions options;

  options.highlighter.language = DocumentLanguage::POSTGRESQL_LEXICAL;

  auto key = keyFor("SELECT 1+2", options);
  auto limits = TextAnnotationLimits{};

  limits.maxWorkBytes = 1;

  auto source = TextAnnotationSnapshot::create(key, "SELECT 1+2", rootBudget(), limits);

  REQUIRE(source);
  CHECK(TextAnnotationScan::create(*source, options).error() == SourceError::PAGE_TOO_LARGE);

  limits.maxWorkBytes = 1024 * 1024;
  limits.maxRuns = 1;

  source = TextAnnotationSnapshot::create(key, "SELECT 1+2", rootBudget(), limits);

  REQUIRE(source);

  auto scan = TextAnnotationScan::create(*source, options);

  REQUIRE(scan);

  bool limited{};

  for (std::size_t turn = 0; turn < MAX_TEST_TURNS; ++turn) {
    const auto progress = scan->advance();

    if (!progress) {
      CHECK(progress.error() == SourceError::PAGE_TOO_LARGE);
      limited = true;

      break;
    }
  }

  CHECK(limited);
  CHECK(scan->result().error() == SourceError::PAGE_TOO_LARGE);
}

TEST_CASE("unsupported lexical profile remains distinct from storage and cancellation") {
  TextAnnotationScanOptions options;

  options.highlighter.language = DocumentLanguage::MYSQL_LEXICAL;

  auto source = snapshotFor("SET SQL_MODE='ANSI_QUOTES'; SELECT \"identifier\";", options);
  auto scan = TextAnnotationScan::create(source, options);

  REQUIRE(scan);

  bool unsupported{};

  for (std::size_t turn = 0; turn < MAX_TEST_TURNS; ++turn) {
    auto progress = scan->advance();

    if (!progress) {
      CHECK(progress.error() == SourceError::UNSUPPORTED);
      unsupported = true;

      break;
    }
  }

  CHECK(unsupported);
  CHECK(scan->result().error() == SourceError::UNSUPPORTED);
}

TEST_CASE("nested comment has profile-qualified support rather than cross-profile assumptions") {
  constexpr std::string_view SOURCE = "/* outer /* nested */ comment */ SELECT $$unclosed body";
  TextAnnotationScanOptions options;

  options.highlighter.language = DocumentLanguage::POSTGRESQL_LEXICAL;
  options.inputBytesPerTurn = 1;

  const auto postgres = scanAll(snapshotFor(SOURCE, options), options);

  CHECK(projected(*postgres) == reference(SOURCE, options.highlighter));

  options.highlighter.language = DocumentLanguage::MYSQL_LEXICAL;

  auto mysql = TextAnnotationScan::create(snapshotFor(SOURCE, options), options);

  REQUIRE(mysql);

  bool unsupported{};

  for (std::size_t turn = 0; turn < MAX_TEST_TURNS; ++turn) {
    const auto progress = mysql->advance();

    if (!progress) {
      CHECK(progress.error() == SourceError::UNSUPPORTED);
      unsupported = true;

      break;
    }
  }

  CHECK(unsupported);
  CHECK(mysql->result().error() == SourceError::UNSUPPORTED);
}

TEST_CASE("finished immutable result does not retain scanner workspace credit") {
  auto budget = rootBudget();
  const auto baseline = budget->usage().bytes;
  auto key = keyFor("plain");
  auto source = TextAnnotationSnapshot::create(key, "plain", budget);

  REQUIRE(source);

  std::shared_ptr<const TextAnnotations> retained;

  {
    auto scan = TextAnnotationScan::create(*source);

    REQUIRE(scan);
    CHECK(budget->usage().work == 1);

    for (std::size_t turn = 0; turn < MAX_TEST_TURNS; ++turn) {
      const auto progress = scan->advance();

      REQUIRE(progress);

      if (progress->status == DocumentHighlightStatus::DONE) {
        retained = *scan->result();

        break;
      }
    }
  }

  REQUIRE(retained);
  CHECK(budget->usage().work == 0);
  CHECK(budget->usage().bytes > baseline);

  retained.reset();
  source->reset();

  CHECK(budget->usage().bytes == baseline);
}
