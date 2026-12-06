// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>

#include "../src/widgets/text_area_layout.hpp"

#include <limits>
#include <string>
#include <utility>

using namespace portals;
using namespace portals::detail;

namespace {

std::string bytes(std::u8string_view source) {
  return {reinterpret_cast<const char *>(source.data()), source.size()};
}

TextAreaLayout layout(std::string_view source, TextAreaLayoutOptions options = {}) {
  auto text = GraphemeText::from(source);

  REQUIRE(text);

  auto indexed = TextAreaLayout::create(std::make_shared<const GraphemeText>(std::move(*text)), options);

  REQUIRE(indexed);

  return std::move(*indexed);
}

void checkMapping(const TextAreaRowProjection &projection) {
  std::size_t nextGrapheme{};
  std::size_t nextColumn{};

  for (const auto &span : projection.spans) {
    CHECK(span.firstGrapheme == nextGrapheme);
    CHECK(span.column == nextColumn);
    CHECK(span.sourceBegin < span.sourceEnd);
    CHECK(span.graphemeCount > 0);

    nextGrapheme += span.graphemeCount;
    nextColumn += span.cells;
  }

  CHECK(nextGrapheme == projection.text.graphemes().size());
  CHECK(nextColumn == static_cast<std::size_t>(projection.text.measure()));
}

} // namespace

TEST_CASE("empty and terminal-newline rows remain distinct") {
  auto empty = layout("");

  REQUIRE(empty.rowCount() == 1);
  CHECK(empty.rows()[0].begin == 0);
  CHECK(empty.rows()[0].end == 0);
  CHECK((empty.locate(0) == TextAreaLocation{0, 0}));

  auto final = layout("a\n");

  REQUIRE(final.rowCount() == 2);
  CHECK(final.text().bytes() == "a\n");
  CHECK(final.rows()[0].end == 1);
  CHECK(final.rows()[0].breakEnd == 2);
  CHECK(final.rows()[1].begin == 2);
  CHECK(final.rows()[1].end == 2);
  CHECK((final.locate(2) == TextAreaLocation{1, 0}));
  CHECK(final.hitTest(1, 1000) == 2);

  const auto projected = final.projectRow(1, 0, 20);

  REQUIRE(projected);
  CHECK(projected->text.bytes().empty());
  CHECK(projected->spans.empty());
}

TEST_CASE("all supported separators preserve original offsets and CRLF is indivisible") {
  const auto source = bytes(u8"a\r\nb\rc\nd\u2028e\u2029");
  auto indexed = layout(source);

  REQUIRE(indexed.rowCount() == 6);
  CHECK(indexed.text().bytes() == source);
  CHECK(indexed.rows()[0].begin == 0);
  CHECK(indexed.rows()[0].end == 1);
  CHECK(indexed.rows()[0].breakEnd == 3);
  CHECK((indexed.locate(1) == TextAreaLocation{0, 1}));
  CHECK((indexed.locate(3) == TextAreaLocation{1, 0}));
  CHECK(indexed.locate(2).error() == TextAreaLayoutError::NOT_BOUNDARY);
  CHECK(indexed.lineStart(3) == 3);
  CHECK(indexed.lineEnd(3) == 4);
  CHECK(indexed.lineStart(source.size()) == source.size());
  CHECK(indexed.lineEnd(source.size()) == source.size());
}

TEST_CASE("tabs expand from logical line origin and preserve byte mappings") {
  auto indexed = layout("a\tb\t");

  CHECK((indexed.locate(1) == TextAreaLocation{0, 1}));
  CHECK((indexed.locate(2) == TextAreaLocation{0, 4}));
  CHECK(indexed.rows()[0].cells == 8);
  CHECK(indexed.hitTest(0, 2, PositionAffinity::BACKWARD) == 1);
  CHECK(indexed.hitTest(0, 2, PositionAffinity::FORWARD) == 2);
  CHECK(indexed.hitTest(0, 4, PositionAffinity::FORWARD) == 2);

  auto projected = indexed.projectRow(0, 2, 4);

  REQUIRE(projected);
  CHECK(projected->text.bytes() == "  b ");
  REQUIRE(projected->spans.size() == 3);
  CHECK(projected->spans[0].sourceBegin == 1);
  CHECK(projected->spans[0].sourceEnd == 2);
  CHECK(projected->spans[0].graphemeCount == 2);
  CHECK(projected->spans[2].sourceBegin == 3);
  checkMapping(*projected);

  auto custom = layout("a\tb", {.tabWidth = 3});

  CHECK((custom.locate(2) == TextAreaLocation{0, 3}));
}

TEST_CASE("wide clusters clip to blanks and never emit partial UTF-8 glyphs") {
  const auto source = bytes(u8"界x");
  auto indexed = layout(source);

  CHECK(indexed.hitTest(0, 1, PositionAffinity::BACKWARD) == 0);
  CHECK(indexed.hitTest(0, 1, PositionAffinity::FORWARD) == 3);

  const auto leftHalf = indexed.projectRow(0, 0, 1);
  const auto rightHalf = indexed.projectRow(0, 1, 2);
  const auto complete = indexed.projectRow(0, 0, 3);

  REQUIRE(leftHalf);
  REQUIRE(rightHalf);
  REQUIRE(complete);
  CHECK(leftHalf->text.bytes() == " ");
  CHECK(rightHalf->text.bytes() == " x");
  CHECK(complete->text.bytes() == source);
  CHECK(leftHalf->spans[0].sourceEnd == 3);
  CHECK(rightHalf->spans[0].sourceBegin == 0);
  checkMapping(*leftHalf);
  checkMapping(*rightHalf);
  checkMapping(*complete);
}

TEST_CASE("combining and emoji clusters remain whole navigation units") {
  const auto source = bytes(u8"e\u0301👩‍💻z");
  auto indexed = layout(source);

  CHECK(indexed.locate(1).error() == TextAreaLayoutError::NOT_BOUNDARY);
  CHECK(indexed.locate(4).error() == TextAreaLayoutError::NOT_BOUNDARY);
  CHECK((indexed.locate(3) == TextAreaLocation{0, 1}));
  CHECK(indexed.hitTest(0, 2, PositionAffinity::BACKWARD) == 3);
  CHECK(indexed.hitTest(0, 2, PositionAffinity::FORWARD) == source.size() - 1);

  auto projected = indexed.projectRow(0, 0, 4);

  REQUIRE(projected);
  CHECK(projected->text.bytes() == source);
  REQUIRE(projected->spans.size() == 3);
  CHECK(projected->spans[1].sourceBegin == 3);
  CHECK(projected->spans[1].sourceEnd == source.size() - 1);
  checkMapping(*projected);
}

TEST_CASE("unsupported controls are replaced without changing source") {
  const std::string source("x\x1b\0y", 4);
  auto indexed = layout(source);
  auto projected = indexed.projectRow(0, 0, 10);

  REQUIRE(projected);
  CHECK(indexed.text().bytes() == source);
  CHECK(projected->text.bytes() == "x??y");
  checkMapping(*projected);
}

TEST_CASE("vertical moves preserve caller preferred cell column across short rows") {
  auto indexed = layout("abcdef\nx\n123456\n");

  CHECK(indexed.moveVertical(5, 1, 5) == 8);
  CHECK(indexed.moveVertical(8, 1, 5) == 14);
  CHECK(indexed.moveVertical(14, -2, 5) == 5);
  CHECK(indexed.moveVertical(5, std::numeric_limits<std::ptrdiff_t>::min(), 5) == 5);
  CHECK(indexed.moveVertical(5, std::numeric_limits<std::ptrdiff_t>::max(), 5) == 16);
  CHECK(indexed.moveVertical(16, 1, 5) == 16);
}

TEST_CASE("index and projection bounds reject whole operations") {
  auto source = std::make_shared<const GraphemeText>(*GraphemeText::from("a\n"));

  CHECK(TextAreaLayout::create(source, {.tabWidth = 0}).error() == TextAreaLayoutError::INVALID_ARGUMENT);
  CHECK(TextAreaLayout::create(source, {.maxLines = 1}).error() == TextAreaLayoutError::LIMIT_EXCEEDED);
  CHECK(TextAreaLayout::create(source, {.maxGraphemes = 1}).error() == TextAreaLayoutError::LIMIT_EXCEEDED);
  CHECK(source->bytes() == "a\n");

  auto indexed = layout(bytes(u8"界\tb"));

  CHECK(indexed.projectRow(0, 0, 4, {.maxBytes = 2, .maxCells = 4}).error() == TextAreaLayoutError::LIMIT_EXCEEDED);
  CHECK(indexed.projectRow(0, 0, 4, {.maxBytes = 100, .maxCells = 3}).error() == TextAreaLayoutError::LIMIT_EXCEEDED);
  CHECK(indexed.projectRow(0, 0, 4, {.maxBytes = 0, .maxCells = 4}).error() == TextAreaLayoutError::LIMIT_EXCEEDED);
  CHECK(indexed.projectRow(1, 0, 1).error() == TextAreaLayoutError::INVALID_ARGUMENT);
  CHECK(indexed.hitTest(1, 0).error() == TextAreaLayoutError::INVALID_ARGUMENT);
  CHECK(indexed.locate(100).error() == TextAreaLayoutError::NOT_BOUNDARY);
  CHECK(indexed.hitTest(0, 1, static_cast<PositionAffinity>(42)).error() == TextAreaLayoutError::INVALID_ARGUMENT);

  auto narrow =
    TextAreaLayout::create(std::make_shared<const GraphemeText>(*GraphemeText::from("\t")), {.maxLineCells = 3});

  CHECK(narrow.error() == TextAreaLayoutError::LIMIT_EXCEEDED);
  CHECK(indexed.text().bytes() == bytes(u8"界\tb"));
}

TEST_CASE("projection can start far inside a long row without retaining its prefix") {
  auto source = std::string(200000, 'x');

  source += "\ty";

  auto indexed = layout(source);
  auto projected = indexed.projectRow(0, 200001, 4);

  REQUIRE(projected);
  CHECK(projected->text.bytes() == "   y");
  CHECK(projected->text.bytes().size() == 4);
  REQUIRE(projected->spans.size() == 2);
  CHECK(projected->spans[0].sourceBegin == 200000);
  CHECK(projected->spans[1].sourceBegin == 200001);
  CHECK(indexed.hitTest(0, 200002, PositionAffinity::FORWARD) == 200001);
  checkMapping(*projected);
}

TEST_CASE("index and projected frames retain independent immutable owners") {
  auto source = std::make_shared<const GraphemeText>(*GraphemeText::from("first\nsecond"));
  auto indexed = TextAreaLayout::create(source);

  REQUIRE(indexed);

  source.reset();

  auto row = indexed->projectRow(1, 0, 6);

  REQUIRE(row);

  auto other = layout("unrelated");

  other = *indexed;
  indexed = TextAreaLayout::create(std::make_shared<const GraphemeText>(*GraphemeText::from("new")));

  CHECK(other.text().bytes() == "first\nsecond");
  CHECK(other.rowCount() == 2);
  CHECK(row->text.bytes() == "second");

  auto otherRow = other.projectRow(0, 0, 5);

  REQUIRE(otherRow);

  *otherRow = *row;

  CHECK(otherRow->text.bytes() == "second");
  checkMapping(*otherRow);
}
