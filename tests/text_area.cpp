// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "../src/widgets/text_area_state.hpp"
#include <doctest.h>
#include <portals/render.hpp>

#include <limits>
#include <source_location>

namespace {
using namespace portals;

template <class T, class E>
T take(std::expected<T, E> value, std::source_location origin = std::source_location::current()) {
  INFO("checked call line=", origin.line());
  REQUIRE(value.has_value());

  if constexpr (!std::is_void_v<T>) {
    return std::move(*value);
  }
}

std::shared_ptr<FiniteTextDocument> document(std::string_view text) {
  FiniteTextDocumentOptions options;

  options.history.maxBytes = 32 * 1024 * 1024;

  return std::shared_ptr<FiniteTextDocument>(take(FiniteTextDocument::create(text, options)));
}

void arrange(TextArea &view, CellSize size = {12, 3}, bool focused = true) {
  REQUIRE(view.sync(focused, true).hasValue());
  take(view.arrange(take(CellRect::from({}, size))));
}

void select(TextArea &view, std::size_t cursor, std::size_t anchor) {
  REQUIRE(view.command(TextAreaCommand::SELECT, {}, false, TextSelection{cursor, anchor}).hasValue());
}

class Sink final : public PaintContext {
public:
  std::vector<RenderCommand> commands;

  std::expected<void, TreeError> submit(std::span<const RenderCommand> input) override {
    for (const auto &command : input) {
      commands.push_back(command);
    }

    return {};
  }
};

CellBuffer render(TextArea &view, CellSize size) {
  Sink sink;

  take(view.paint(sink));

  return take(renderFullFrame(size, sink.commands));
}

std::string row(const CellBuffer &buffer, std::int32_t y, std::int32_t width) {
  std::string result;

  for (std::int32_t x = 0; x < width; ++x) {
    const auto cell = take(buffer.at({x, y}));

    if (cell.cell.kind != CellKind::CONTINUATION) {
      result += cell.glyph;
    }
  }

  return result;
}
} // namespace

TEST_CASE("TextArea preserves raw mixed separators and uses an explicit Enter policy") {
  auto source = document("a\r\nb\n");
  TextAreaOptions options;

  options.newline = TextAreaNewline::CRLF;

  TextArea view(source, options);

  arrange(view);
  CHECK(view.status().lineCount == 3);
  REQUIRE(view.command(TextAreaCommand::END).hasValue());
  CHECK(view.status().selection.cursor == 1);

  const auto inserted = view.command(TextAreaCommand::NEWLINE);

  REQUIRE(inserted.hasValue());
  CHECK(inserted.accepted);
  CHECK(source->text().bytes() == "a\r\n\r\nb\n");
  REQUIRE(view.command(TextAreaCommand::UNDO).hasValue());
  CHECK(source->text().bytes() == "a\r\nb\n");
  CHECK(view.status().selection.cursor == 1);
  REQUIRE(view.command(TextAreaCommand::REDO).hasValue());
  CHECK(source->text().bytes() == "a\r\n\r\nb\n");
}

TEST_CASE("TextArea groups typed text but keeps paste and programmatic insertion separate") {
  auto source = document("");
  TextArea view(source);

  arrange(view);
  REQUIRE(view.command(TextAreaCommand::TYPE, "a").hasValue());
  REQUIRE(view.command(TextAreaCommand::TYPE, "b").hasValue());
  REQUIRE(view.command(TextAreaCommand::PASTE, "\ncd").hasValue());
  REQUIRE(view.command(TextAreaCommand::INSERT, "!").hasValue());
  REQUIRE(view.command(TextAreaCommand::UNDO).hasValue());
  CHECK(source->text().bytes() == "ab\ncd");
  REQUIRE(view.command(TextAreaCommand::UNDO).hasValue());
  CHECK(source->text().bytes() == "ab");
  REQUIRE(view.command(TextAreaCommand::UNDO).hasValue());
  CHECK(source->text().bytes().empty());
}

TEST_CASE("TextArea vertical motion retains a visual preferred column through short rows and tabs") {
  auto source = document("ab\tz\nx\nabcdef");
  TextArea view(source);

  arrange(view);
  select(view, 4, 4);
  REQUIRE(view.command(TextAreaCommand::DOWN).hasValue());
  CHECK(view.status().selection.cursor == 6);
  REQUIRE(view.command(TextAreaCommand::DOWN).hasValue());
  CHECK(view.status().selection.cursor == 12);
  REQUIRE(view.command(TextAreaCommand::UP).hasValue());
  CHECK(view.status().selection.cursor == 6);
  REQUIRE(view.command(TextAreaCommand::UP, {}, true).hasValue());
  CHECK(view.status().selection == TextSelection{4, 6});

  select(view, 1, 1);
  REQUIRE(view.command(TextAreaCommand::DOWN).hasValue());
  CHECK(view.status().selection.cursor == 6);
  REQUIRE(view.command(TextAreaCommand::DOWN).hasValue());
  CHECK(view.status().selection.cursor == 8);
}

TEST_CASE("TextArea Unicode deletion and CRLF motion never split a source grapheme") {
  const std::string combining = "e\xCC\x81";
  const std::string wide = "\xE4\xB8\xAD";
  auto source = document(combining + wide + "\r\nx");
  TextArea view(source);

  arrange(view);
  REQUIRE(view.command(TextAreaCommand::RIGHT).hasValue());
  CHECK(view.status().selection.cursor == combining.size());
  REQUIRE(view.command(TextAreaCommand::RIGHT).hasValue());
  CHECK(view.status().selection.cursor == combining.size() + wide.size());
  REQUIRE(view.command(TextAreaCommand::RIGHT).hasValue());
  CHECK(view.status().selection.cursor == combining.size() + wide.size() + 2);
  REQUIRE(view.command(TextAreaCommand::ERASE_BACKWARD).hasValue());
  CHECK(source->text().bytes() == combining + wide + "x");
  REQUIRE(view.command(TextAreaCommand::ERASE_BACKWARD).hasValue());
  CHECK(source->text().bytes() == combining + "x");
  REQUIRE(view.command(TextAreaCommand::ERASE_BACKWARD).hasValue());
  CHECK(source->text().bytes() == "x");
}

TEST_CASE("TextArea horizontal clipping never emits half a wide glyph and tab hits return source boundaries") {
  const std::string wide = "\xE4\xB8\xAD";
  auto source = document("a\t" + wide + "b");
  TextArea view(source);

  arrange(view, {2, 1}, false);
  REQUIRE(view.command(TextAreaCommand::HORIZONTAL_SCROLL, {}, false, {}, 5).hasValue());
  CHECK(view.status().firstVisibleColumn == 5);
  CHECK(row(render(view, {2, 1}), 0, 2) == " b");
  REQUIRE(view.command(TextAreaCommand::HORIZONTAL_SCROLL, {}, false, {}, -4).hasValue());
  REQUIRE(view.click({1, 0}).hasValue());
  CHECK(view.status().selection.cursor == 1);
  CHECK(source->text().nextCursor(view.status().selection.cursor).has_value());
}

TEST_CASE("TextArea End and wheel stop at the last full page") {
  auto source = document("0\n1\n2\n3\n4\n5\n6\n7\n8\n9");
  TextArea view(source);

  arrange(view, {8, 3});
  REQUIRE(view.command(TextAreaCommand::DOCUMENT_END).hasValue());
  CHECK(view.status().firstVisibleLine == 7);
  REQUIRE(view.command(TextAreaCommand::SCROLL, {}, false, {}, std::numeric_limits<std::int64_t>::max()).hasValue());
  CHECK(view.status().firstVisibleLine == 7);
  CHECK(row(render(view, {8, 3}), 2, 8).starts_with("9"));
  REQUIRE(view.command(TextAreaCommand::SCROLL, {}, false, {}, std::numeric_limits<std::int64_t>::min()).hasValue());
  CHECK(view.status().firstVisibleLine == 0);
  CHECK(view.status().selection.cursor == source->text().bytes().size());
}

TEST_CASE("TextArea views have independent positions while Undo restores the original initiating view") {
  auto source = document("abcd");
  TextArea first(source);
  TextArea second(source);

  arrange(first);
  arrange(second);
  select(first, 1, 1);
  REQUIRE(first.command(TextAreaCommand::TYPE, "x").hasValue());
  REQUIRE(second.sync(true, true).hasValue());
  select(second, 4, 4);
  REQUIRE(second.command(TextAreaCommand::UNDO).hasValue());
  CHECK(source->text().bytes() == "abcd");
  CHECK(first.status().selection == TextSelection{1, 1});
  CHECK(second.status().selection == TextSelection{3, 3});
  REQUIRE(first.sync(true, true).hasValue());
  CHECK(row(render(first, {12, 3}), 0, 12).starts_with("abcd"));
}

TEST_CASE("TextArea read-only still selects and copies exact raw source") {
  auto source = document("a\tb\r\nc");
  TextAreaOptions options;

  options.readOnly = true;

  TextArea view(source, options);

  arrange(view);
  REQUIRE(view.command(TextAreaCommand::SELECT_ALL).hasValue());
  CHECK(take(view.clipboardSnapshot()).bytes == "a\tb\r\nc");

  for (const auto command : {TextAreaCommand::TYPE, TextAreaCommand::PASTE, TextAreaCommand::CUT,
                             TextAreaCommand::CLEAR, TextAreaCommand::UNDO}) {
    const auto rejected = view.command(command, "replacement");

    CHECK_FALSE(rejected.accepted);
    CHECK(rejected.presentationError == TreeError::WOULD_BLOCK);
  }

  CHECK(source->text().bytes() == "a\tb\r\nc");
  REQUIRE(view.setReadOnly(false).hasValue());
  REQUIRE(view.command(TextAreaCommand::CLEAR).hasValue());
  CHECK(source->text().bytes().empty());
  REQUIRE(view.command(TextAreaCommand::UNDO).hasValue());
  CHECK(source->text().bytes() == "a\tb\r\nc");
}

TEST_CASE("TextArea clipboard qualification rejects another view edit and selection-only changes") {
  auto source = document("abcdef");
  TextArea view(source);
  TextArea other(source);

  arrange(view);
  arrange(other);
  select(view, 4, 1);

  const auto original = take(view.clipboardSnapshot());

  CHECK(original.bytes == "bcd");
  CHECK(view.matchesClipboardSnapshot(original));
  REQUIRE(other.command(TextAreaCommand::TYPE, "x").hasValue());
  CHECK_FALSE(view.matchesClipboardSnapshot(original));

  const auto afterEdit = take(view.clipboardSnapshot());

  REQUIRE(view.command(TextAreaCommand::RIGHT).hasValue());
  CHECK_FALSE(view.matchesClipboardSnapshot(afterEdit));
}

TEST_CASE("TextArea reports accepted text separately from failed layout and never paints stale text") {
  auto source = document("a");
  TextAreaOptions options;

  options.maxLines = 1;

  TextArea view(source, options);

  arrange(view, {4, 2}, false);
  CHECK(row(render(view, {4, 2}), 0, 4) == "a   ");
  REQUIRE(view.command(TextAreaCommand::DOCUMENT_END).hasValue());

  const auto changed = view.command(TextAreaCommand::NEWLINE);

  CHECK(changed.accepted);
  CHECK(changed.presentationError == TreeError::WOULD_BLOCK);
  CHECK(source->text().bytes() == "a\n");
  CHECK_FALSE(view.status().prepared);
  CHECK(row(render(view, {4, 2}), 0, 4) == "    ");

  const auto repaired = view.command(TextAreaCommand::ERASE_BACKWARD);

  REQUIRE(repaired.hasValue());
  CHECK(repaired.accepted);
  CHECK(source->text().bytes() == "a");
  CHECK(row(render(view, {4, 2}), 0, 4) == "a   ");
}

TEST_CASE("TextArea retires a stale prepared frame once when a direct edit exceeds layout bounds") {
  auto source = document("old");
  TextAreaOptions options;

  options.maxLines = 1;

  TextArea view(source, options);

  arrange(view, {6, 2}, false);
  REQUIRE(view.status().prepared);
  REQUIRE(row(render(view, {6, 2}), 0, 6) == "old   ");
  take(source->replace(0, source->text().bytes().size(), "new\nline"));

  const auto retired = view.sync(false, true);

  CHECK(retired.changed);
  CHECK_FALSE(retired.accepted);
  CHECK_FALSE(retired.documentError.has_value());
  CHECK(retired.presentationError == TreeError::WOULD_BLOCK);
  CHECK_FALSE(view.status().prepared);
  CHECK(row(render(view, {6, 2}), 0, 6) == "      ");
  CHECK(source->text().bytes() == "new\nline");

  const auto repeated = view.sync(false, true);

  CHECK_FALSE(repeated.changed);
  CHECK_FALSE(repeated.accepted);
  CHECK(repeated.presentationError == TreeError::WOULD_BLOCK);
  CHECK_FALSE(view.status().prepared);
}

TEST_CASE("TextArea configuration and complete clipboard payload bounds reject without truncation") {
  auto source = document("abcdef");
  TextAreaOptions options;

  options.maxClipboardBytes = 3;

  TextArea view(source, options);

  arrange(view);
  REQUIRE(view.command(TextAreaCommand::SELECT_ALL).hasValue());
  CHECK(view.clipboardSnapshot().error() == TextDocumentError::WOULD_BLOCK);
  CHECK(source->text().bytes() == "abcdef");

  options.tabWidth = 0;
  TextArea invalid(source, options);

  CHECK(invalid.sync(true, true).presentationError == TreeError::INVALID_ARGUMENT);
  CHECK_FALSE(invalid.status().live);
}

TEST_CASE("TextArea selection and caret styles preserve whole graphemes with caret priority") {
  auto source = document("abcd");
  TextAreaOptions options;

  options.style.normal.foreground = RgbColor{1, 2, 3};
  options.style.focused = options.style.normal;
  options.selection.foreground = RgbColor{4, 5, 6};
  options.cursor.foreground = RgbColor{7, 8, 9};

  TextArea view(source, options);

  arrange(view, {8, 2});
  select(view, 2, 0);

  const auto buffer = render(view, {8, 2});

  CHECK(take(buffer.at({0, 0})).style.foreground == options.selection.foreground);
  CHECK(take(buffer.at({1, 0})).style.foreground == options.selection.foreground);
  CHECK(take(buffer.at({2, 0})).style.foreground == options.cursor.foreground);
  CHECK(take(buffer.at({3, 0})).style.foreground == options.style.normal.foreground);
}

TEST_CASE("TextArea owning text snapshots preserve raw bytes after source changes and view removal") {
  auto source = document("first\r\n\tsecond\n");
  auto view = std::make_unique<TextArea>(source);

  arrange(*view);

  const auto original = take(view->textSnapshot());

  REQUIRE(view->command(TextAreaCommand::DOCUMENT_END).hasValue());
  REQUIRE(view->command(TextAreaCommand::TYPE, "later").hasValue());
  CHECK(original.version.revision != view->status().version.revision);
  CHECK(original.bytes == "first\r\n\tsecond\n");
  CHECK(take(view->textSnapshot()).bytes == "first\r\n\tsecond\nlater");
  view.reset();
  source.reset();
  CHECK(original.bytes == "first\r\n\tsecond\n");
}
