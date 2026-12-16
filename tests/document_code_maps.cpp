// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "../src/widgets/document_view_state.hpp"
#include <doctest.h>
#include <limits>

namespace {
using namespace portals;
using namespace portals::detail;

DocumentPrepareIntent intent() {
  DocumentPrepareIntent value;
  value.viewport = {80, 25};
  value.config.codeSyntax.emplace();
  value.config.codeSyntax->language = findCodeLanguage("d");
  return value;
}
} // namespace

TEST_CASE("code maps retain original 64-bit grapheme bytes and logical row order") {
  auto selected = intent();
  DocumentScan scan;
  constexpr auto ORIGIN = std::uint64_t{1} << 34;
  mapDocumentCode(scan, selected, ORIGIN, 0, ORIGIN, ORIGIN + 2);
  mapDocumentCode(scan, selected, ORIGIN, 3, ORIGIN + 2, ORIGIN + 6);
  mapDocumentCode(scan, selected, ORIGIN + 8, 0, ORIGIN + 8, ORIGIN + 10);
  REQUIRE(scan.codeMaps.size() == 3);
  CHECK(scan.codeMaps[1].sourceBegin == ORIGIN + 2);
  CHECK(scan.codeMaps[1].sourceEnd == ORIGIN + 6);
  CHECK(scan.codeMaps[1].renderedBegin == 3);
  DocumentPreparedFrame frame;
  frame.anchors = {ORIGIN + 8};
  projectDocumentCodeMaps(frame, scan);
  REQUIRE(frame.codeMaps.size() == 1);
  CHECK(frame.codeMaps[0].rowOffset == ORIGIN + 8);
  CHECK_FALSE(frame.codeMapsLimited);
  CHECK(scan.codeMaps.size() == 3);
  trimDocumentCodeMaps(scan, ORIGIN + 8);
  REQUIRE(scan.codeMaps.size() == 1);
  CHECK(scan.codeMaps[0].sourceBegin == ORIGIN + 8);
}

TEST_CASE("plain and HEX paths allocate no code maps") {
  DocumentScan scan;
  DocumentPrepareIntent plain;
  mapDocumentCode(scan, plain, 0, 0, 0, 1);
  CHECK(scan.codeMaps.empty());
  CHECK(scan.codeMaps.capacity() == 0);
  auto hex = intent();
  hex.config.mode = DocumentViewMode::HEX;
  mapDocumentCode(scan, hex, 0, 0, 0, 1);
  CHECK(scan.codeMaps.empty());
  CHECK(scan.codeMaps.capacity() == 0);
}

TEST_CASE("code map limits preserve the independently prepared readable rows") {
  auto selected = intent();
  selected.config.maxFrameCells = 2;
  DocumentScan scan;
  scan.row = "readable";
  mapDocumentCode(scan, selected, 0, 0, 0, 1);
  mapDocumentCode(scan, selected, 0, 1, 1, 2);
  REQUIRE(scan.codeMaps.size() == 2);
  mapDocumentCode(scan, selected, 0, 2, 2, 3);
  CHECK(scan.codeMapsLimited);
  CHECK(scan.codeMaps.empty());
  CHECK(scan.row == "readable");
  mapDocumentCode(scan, selected, 0, 3, 3, 4);
  CHECK(scan.codeMaps.empty());
  DocumentPreparedFrame frame;
  frame.anchors = {0};
  projectDocumentCodeMaps(frame, scan);
  CHECK(frame.codeMapsLimited);
  CHECK(frame.codeMaps.empty());
}

TEST_CASE("code syntax profile validation compares pointers without dereferencing foreign entries") {
  CHECK(validDocumentCodeSyntax({}));
  auto selected = intent();
  CHECK(validDocumentCodeSyntax(selected.config.codeSyntax));
  const CodeLanguageProfile foreign{"d", "d"};
  selected.config.codeSyntax->language = &foreign;
  CHECK_FALSE(validDocumentCodeSyntax(selected.config.codeSyntax));
  selected = intent();
  selected.config.codeSyntax->previewBytes = 0;
  CHECK_FALSE(validDocumentCodeSyntax(selected.config.codeSyntax));
  selected = intent();
  selected.config.codeSyntax->previewLexerBytes = std::numeric_limits<std::size_t>::max();
  CHECK_FALSE(validDocumentCodeSyntax(selected.config.codeSyntax));
}

TEST_CASE("code map allocation peaks are charged and arithmetic is checked") {
  auto selected = intent();
  auto plain = selected.config;
  plain.codeSyntax.reset();
  const auto base = documentPreparationBytes({80, 25}, plain);
  const auto coded = documentPreparationBytes({80, 25}, selected.config);
  REQUIRE(base);
  REQUIRE(coded);
  const auto capacity = documentCodeMapCapacity({80, 25}, selected.config);
  REQUIRE(capacity);
  CHECK(*capacity == 80 * 26);
  CHECK(*coded - *base == *capacity * sizeof(DocumentCodeMap) * DOCUMENT_CODE_MAP_STAGING_FACTOR);
  const auto frame = documentPreparationBytes({80, 25}, selected.config, {.frame = true});
  REQUIRE(frame);
  CHECK(*frame - *base == *capacity * sizeof(DocumentCodeMap));
  selected.config.maxFrameCells = std::numeric_limits<std::size_t>::max() / 2;
  const auto overflow = documentPreparationBytes(
    {std::numeric_limits<std::int32_t>::max(), std::numeric_limits<std::int32_t>::max()}, selected.config);
  REQUIRE_FALSE(overflow);
  CHECK(overflow.error() == SourceError::PAGE_TOO_LARGE);
}
