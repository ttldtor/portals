// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <doctest.h>
#include <portals/editable_document.hpp>
#include <portals/text_document.hpp>

#include <algorithm>
#include <array>
#include <future>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {
using namespace portals;
constexpr std::size_t STEP_BYTES = 16;
constexpr std::size_t MAX_STEPS = 4096;

template <class T, class E> T checked(std::expected<T, E> result) {
  if (!result) {
    if constexpr (requires { result.error().code; }) {
      INFO("error code: ", static_cast<int>(result.error().code));
      REQUIRE(result.has_value());
    } else {
      INFO("error code: ", static_cast<int>(result.error()));
      REQUIRE(result.has_value());
    }
  }
  return std::move(*result);
}

template <class E> void checkedVoid(std::expected<void, E> result) {
  if (!result) {
    if constexpr (requires { result.error().code; }) {
      INFO("error code: ", static_cast<int>(result.error().code));
      REQUIRE(result.has_value());
    } else {
      INFO("error code: ", static_cast<int>(result.error()));
      REQUIRE(result.has_value());
    }
  }
}

void finish(EditableDocument &document, PreparedDocumentEdit prepared) {
  for (std::size_t step = 0; step < MAX_STEPS; ++step) {
    auto progress = checked(document.advanceEdit(prepared));
    if (progress.state == EditableDocumentPreparationState::READY) {
      checked(document.commitEdit(std::move(prepared)));
      return;
    }
  }
  FAIL("Edit preparation exceeded the bounded step limit");
}

std::string readAll(EditableDocument &document) {
  const auto current = checked(document.observe());
  REQUIRE(current.byteExtent.has_value());
  std::string text(static_cast<std::size_t>(*current.byteExtent), '\0');
  std::size_t done = 0;
  while (done < text.size()) {
    auto destination = std::as_writable_bytes(std::span(text)).subspan(done);
    const auto part = checked(document.read({current.version.revision, done}, destination, {}));
    REQUIRE(part.bytesRead > 0);
    REQUIRE(part.bytesRead <= destination.size());
    done += part.bytesRead;
  }
  return text;
}

PositionReply resolveEditable(EditableDocument &document, const ModelBookmark &mark) {
  const auto current = checked(document.observe());
  const auto session = checked(ModelResource::create()).identity;
  const PositionRequest request{session, current.version.revision, 1, mark};
  for (std::size_t step = 0; step < MAX_STEPS; ++step) {
    auto reply = checked(document.resolve(request));
    REQUIRE(positionReplyMatches(request, reply));
    if (reply.state != PositionResolution::PENDING) {
      return reply;
    }
  }
  FAIL("Position resolution exceeded the bounded step limit");
  return {};
}

PositionReply resolveFinite(FiniteTextDocument &document, const ModelBookmark &mark) {
  const PositionRequest request{document.session(), document.revision(), 1, mark};
  auto reply = checked(document.resolve(request));
  REQUIRE(positionReplyMatches(request, reply));
  return reply;
}

struct Marks {
  ModelBookmark editable;
  ModelBookmark finite;
};

void compare(EditableDocument &editable, FiniteTextDocument &finite, const std::vector<Marks> &marks) {
  CHECK(readAll(editable) == finite.text().bytes());
  for (std::size_t index = 0; index < marks.size(); ++index) {
    CAPTURE(index);
    const auto actual = resolveEditable(editable, marks[index].editable);
    const auto expected = resolveFinite(finite, marks[index].finite);
    REQUIRE((actual.state == PositionResolution::EXACT || actual.state == PositionResolution::NEAREST));
    REQUIRE((expected.state == PositionResolution::EXACT || expected.state == PositionResolution::NEAREST));
    CHECK(actual.state == expected.state);
    CHECK(actual.position.offset == expected.position.offset);
  }
}

struct Splice {
  std::size_t first;
  std::size_t last;
  std::string text;
};
} // namespace

TEST_CASE("batch bookmark mapping agrees with right-to-left single edits") {
  std::async(std::launch::async, [] {
    constexpr std::string_view INITIAL = "abcdefghijklmnopqrstuvwxyz012345";
    for (std::size_t round = 0; round < 16; ++round) {
      CAPTURE(round);
      auto budget = checked(SourceBudget::create({}));
      auto provider = std::make_shared<MemoryDocumentProvider>(std::make_shared<const std::string>(INITIAL));
      auto editable = checked(EditableDocument::create(provider, budget));
      auto finite = checked(FiniteTextDocument::create(INITIAL));
      const auto initial = checked(editable->observe());
      std::vector<Marks> marks;
      for (std::size_t offset = 0; offset <= INITIAL.size(); ++offset) {
        for (const auto affinity : {PositionAffinity::FORWARD, PositionAffinity::BACKWARD}) {
          auto mark = checked(ModelBookmark::create(
            initial.version.resource, {PositionKind::TEXT, {}, offset, initial.version.revision, affinity}));
          marks.push_back({std::move(mark), checked(finite->bookmark(offset, affinity))});
        }
      }

      const auto start = 2 + round % 7;
      std::vector<Splice> splices;
      switch (round % 4) {
      case 0:
        splices = {{start, start + 2, ""}, {start + 2, start + 2, "XY"}, {start + 5, start + 7, "Q"}};
        break;
      case 1:
        splices = {{start, start, "XY"}, {start + 1, start + 3, ""}, {start + 5, start + 6, "PQ"}};
        break;
      case 2:
        splices = {{start, start + 1, "Q"}, {start + 1, start + 3, ""}};
        break;
      default:
        splices = {{start, start + 3, "XYZW"}};
        break;
      }
      std::vector<EditableTextReplacement> changes;
      for (const auto &splice : splices) {
        REQUIRE(INITIAL.substr(splice.first, splice.last - splice.first) != splice.text);
        changes.push_back({splice.first, splice.last, splice.text});
      }
      finish(*editable, checked(editable->beginEdit(initial.version, changes, {0, 0}, TextHistoryKind::PROGRAMMATIC,
                                                    {STEP_BYTES, 1024})));
      for (auto it = splices.rbegin(); it != splices.rend(); ++it) {
        checkedVoid(finite->replace(it->first, it->last, it->text, TextHistoryKind::PROGRAMMATIC));
      }
      REQUIRE(finite->text().bytes() != INITIAL);
      compare(*editable, *finite, marks);

      auto version = checked(editable->observe()).version;
      finish(*editable, checked(editable->beginUndo(version, {STEP_BYTES, 1024})));
      for (std::size_t i = 0; i < splices.size(); ++i)
        checkedVoid(finite->undo());
      compare(*editable, *finite, marks);

      version = checked(editable->observe()).version;
      finish(*editable, checked(editable->beginRedo(version, {STEP_BYTES, 1024})));
      for (std::size_t i = 0; i < splices.size(); ++i)
        checkedVoid(finite->redo());
      compare(*editable, *finite, marks);
    }
  }).get();
}

TEST_CASE("collocated insertion and replacement preserve bookmark affinities") {
  std::async(std::launch::async, [] {
    for (const std::size_t start : {0, 2}) {
      CAPTURE(start);

      const auto initialText = std::string(start, '_') + "abc";
      auto budget = checked(SourceBudget::create({}));
      auto provider = std::make_shared<MemoryDocumentProvider>(std::make_shared<const std::string>(initialText));
      auto editable = checked(EditableDocument::create(provider, budget));
      auto finite = checked(FiniteTextDocument::create(initialText));
      const auto initial = checked(editable->observe());
      std::vector<Marks> marks;

      for (std::size_t offset = 0; offset <= initialText.size(); ++offset) {
        for (const auto affinity : {PositionAffinity::FORWARD, PositionAffinity::BACKWARD}) {
          auto mark = checked(ModelBookmark::create(
            initial.version.resource, {PositionKind::TEXT, {}, offset, initial.version.revision, affinity}));

          marks.push_back({std::move(mark), checked(finite->bookmark(offset, affinity))});
        }
      }

      // A zero-width insertion and the following replacement share a legal base edge.
      const std::array<EditableTextReplacement, 2> changes{{{start, start, "XY"}, {start, start + 1, "Z"}}};

      finish(*editable, checked(editable->beginEdit(initial.version, changes, {0, 0}, TextHistoryKind::PROGRAMMATIC,
                                                    {STEP_BYTES, 1024})));
      checkedVoid(finite->replace(start, start + 1, "Z", TextHistoryKind::PROGRAMMATIC));
      checkedVoid(finite->replace(start, start, "XY", TextHistoryKind::PROGRAMMATIC));
      REQUIRE(finite->text().bytes() == std::string(start, '_') + "XYZbc");
      compare(*editable, *finite, marks);

      auto version = checked(editable->observe()).version;

      finish(*editable, checked(editable->beginUndo(version, {STEP_BYTES, 1024})));
      checkedVoid(finite->undo());
      checkedVoid(finite->undo());
      REQUIRE(finite->text().bytes() == initialText);
      compare(*editable, *finite, marks);

      version = checked(editable->observe()).version;

      finish(*editable, checked(editable->beginRedo(version, {STEP_BYTES, 1024})));
      checkedVoid(finite->redo());
      checkedVoid(finite->redo());
      REQUIRE(finite->text().bytes() == std::string(start, '_') + "XYZbc");
      compare(*editable, *finite, marks);
    }
  }).get();
}
