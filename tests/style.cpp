// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0 AND MIT
// Portals implementation and test logic: BSL-1.0.
// Adapted Textual palette values: Copyright (c) 2021 Will McGugan, MIT.
// See vendor/textual/LICENSE and README.md for the retained notice and provenance.
#include "support/vt_oracle.hpp"
#include <portals/controls.hpp>
#include <portals/diff.hpp>
#include <portals/line_edit.hpp>
#include <portals/scroll_controls.hpp>
#include <portals/style.hpp>
#include <portals/text_area.hpp>
#include <portals/virtual_table.hpp>

#include <array>
#include <fstream>
#include <iostream>
#include <thread>

namespace allocation_test {
thread_local std::ptrdiff_t remaining = -1;
}

void *operator new(std::size_t size) {
  if (allocation_test::remaining == 0) {
    throw std::bad_alloc();
  }

  if (allocation_test::remaining > 0) {
    --allocation_test::remaining;
  }

  if (void *p = std::malloc(size ? size : 1)) {
    return p;
  }

  throw std::bad_alloc();
}

void operator delete(void *p) noexcept {
  std::free(p);
}

void operator delete(void *p, std::size_t) noexcept {
  std::free(p);
}

void *operator new[](std::size_t size) {
  return ::operator new(size);
}

void operator delete[](void *p) noexcept {
  ::operator delete(p);
}

void operator delete[](void *p, std::size_t) noexcept {
  ::operator delete(p);
}

void *operator new(std::size_t size, const std::nothrow_t &) noexcept {
  try {
    return ::operator new(size);
  } catch (...) {
    return nullptr;
  }
}

void *operator new[](std::size_t size, const std::nothrow_t &) noexcept {
  try {
    return ::operator new[](size);
  } catch (...) {
    return nullptr;
  }
}

void operator delete(void *p, const std::nothrow_t &) noexcept {
  ::operator delete(p);
}

void operator delete[](void *p, const std::nothrow_t &) noexcept {
  ::operator delete[](p);
}

namespace {
using namespace portals;
int failures{};

void check(bool condition, const char *message) {
  if (!condition) {
    std::cerr << message << '\n';
    ++failures;
  }
}

template <class T, class E> T take(std::expected<T, E> result) {
  if (!result) {
    std::cerr << "fixture failed\n";
    std::abort();
  }

  if constexpr (!std::is_void_v<T>) {
    return std::move(*result);
  }
}

struct Fixture {
  std::unique_ptr<Scheduler> scheduler = take(Scheduler::create());
  std::unique_ptr<WidgetTree> tree = take(WidgetTree::create(*scheduler));
  Node<Widget> root = take(tree->root());
  StyleEngine styles{*tree};
};

ComputedStyle readStyle(Fixture &fixture, Node<Widget> node) {
  ComputedStyle result;

  take(fixture.tree->read(node, [&](const Widget &widget) {
    result = widget.computedStyle()->flatten();
  }));

  return result;
}

struct Sink : PaintContext {
  std::vector<RenderCommand> commands;

  std::expected<void, TreeError> submit(std::span<const RenderCommand> values) override {
    for (const auto &command : values) {
      commands.push_back(command);
    }

    return {};
  }
};

CellBuffer paint(Fixture &fixture, Node<Widget> node, CellSize size = {16, 3}) {
  std::optional<CellBuffer> result;
  const auto bounds = take(CellRect::from({}, size));

  take(fixture.tree->frame([&] {
    take(fixture.tree->arrange(fixture.root, bounds, bounds));
    take(fixture.tree->arrange(node, bounds, bounds));
    Sink sink;

    take(fixture.tree->paint(node, sink));
    result.emplace(take(renderFullFrame(size, sink.commands)));
  }));

  return std::move(*result);
}

void parserAndCascade(const char *themeDirectory) {
  auto parsed = take(parsePss("Button { foreground: #ff0000; min-width: 12; }"));
  auto style = resolveStyle(parsed, {"Button", "", {}});

  check(style.normal.foreground == RgbColor{255, 0, 0} && style.minWidth == 12,
        "PSS affects computed paint and layout values");

  auto bad = parsePss("Button {\n foreground: banana;\n}");

  check(!bad && bad.error().line == 2 && bad.error().column == 14,
        "malformed value reports exact one-based line and byte column");

  for (std::string_view source :
       {"Button { x: true; }", "Button:selected { min-width: 1; }", "Button { min-width: -1; }",
        "Button { min-width: 2147483648; }", "Button { foreground: #000000 }", "Button > Label {}", "/* unfinished",
        "Button:unknown {}", "Button#a#b {}", "Button:focused:normal {}"}) {
    check(!parsePss(source), "strict v0 rejects unsupported grammar and values");
  }

  auto sheet = take(parsePss("* {foreground: #000001; background: #000002; bold: true;}"
                             ".primary {foreground: #000003;} Button.primary.hot:focused {foreground: #000004;}"
                             "#save {foreground: #000005;} Button#save.primary.hot:focused {foreground: #000006;}"
                             "#save {background: #000007; bold: false;}"));
  auto matching = resolveStyle(sheet, {"Button", "save", {"hot", "primary"}});

  check(matching.normal.foreground == RgbColor{0, 0, 5} && matching.focused.foreground == RgbColor{0, 0, 6} &&
          matching.focused.background == RgbColor{0, 0, 7} && !matching.normal.bold,
        "compound selector specificity cascades each declaration independently");
  check(resolveStyle(sheet, {"Label", "", {}}).normal.foreground == RgbColor{0, 0, 1},
        "unmatched compound rules do not leak to another type");

  for (const auto name : {"modern", "turbo"}) {
    std::ifstream input(std::string(themeDirectory) + "/" + name + ".pss");
    std::string source{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};

    check(input.good() || input.eof(), "shipped theme is readable");
    check(!source.empty(), "shipped theme contains rules");

    auto fromPss = take(parsePss(source));
    auto fromCpp = std::string_view(name) == "modern" ? modernTheme() : turboTheme();

    for (const auto type :
         {"Button", "CheckBox", "LineEdit", "Table", "Custom", "RadioGroup", "LogView", "DocumentView", "Slider"}) {
      check(resolveStyle(fromPss, {type, "", {}}) == resolveStyle(fromCpp, {type, "", {}}),
            "typed factory and shipped PSS give identical complete styles");
    }
    for (const auto type : {"RadioGroup", "Slider"}) {
      check(resolveStyle(fromPss, {.type = type}, {}, true) == resolveStyle(fromCpp, {.type = type}, {}, true),
            "typed factory and shipped PSS give identical complete read-only styles");
    }
  }
}

void transactionsAndControls() {
  Fixture fixture;
  ControlStyle manual;

  manual.normal.underline = true;

  auto first = take(fixture.tree->emplace<Button>(fixture.root, take(GraphemeText::from("Save")), manual));
  auto second = take(fixture.tree->emplace<CheckBox>(fixture.root, take(GraphemeText::from("Flag"))));
  auto router = take(EventRouter::create(*fixture.tree));
  int activations{};
  auto action = take(bindButton(*router, first, [&] {
    ++activations;
  }));

  take(fixture.styles.bind(first, {"Button", "save", {"primary"}}));
  take(fixture.styles.bind(second, {"CheckBox", "flag", {}}));
  take(fixture.tree->consumeFrameRequest());
  check(take(fixture.styles.replacePss("* {foreground: #123456;}")) == Invalidation::PAINT,
        "color-only replacement requests paint");
  check(take(fixture.tree->consumeFrameRequest()) == Invalidation::PAINT, "paint does not request layout");
  check(readStyle(fixture, first).normal.underline, "unspecified declarations preserve manual options");

  const auto before = readStyle(fixture, first);
  const auto revision = fixture.styles.revision();
  auto invalid = fixture.styles.replacePss("* {foreground: #ffffff;}\nButton { min-width: wrong; }");

  check(!invalid && invalid.error().line == 2 && fixture.styles.revision() == revision &&
          readStyle(fixture, first) == before && take(fixture.tree->consumeFrameRequest()) == Invalidation::NONE,
        "parse failure retains whole sheet, revision, widgets and pending work");
  take(fixture.tree->frame([&] {
    auto rejected = fixture.styles.replace(turboTheme());

    check(!rejected && rejected.error().cause == TreeError::WOULD_BLOCK, "theme switch during a frame is rejected");
    take(fixture.tree->read(first, [&](const Widget &widget) {
      check(widget.styleRevision() == revision, "first node retains frame style revision");
    }));
    take(fixture.tree->read(second, [&](const Widget &widget) {
      check(widget.styleRevision() == revision, "second node retains same frame style revision");
    }));
  }));

  check(take(fixture.styles.replacePss("* {foreground: #123456;} Button {min-width: 20;}")) == Invalidation::LAYOUT,
        "metric replacement requests layout");
  check(take(fixture.tree->measure(first, {100, 3})).width == 20, "style metric affects actual widget measurement");

  auto buffer = paint(fixture, first, {24, 1});

  check(take(buffer.at({0, 0})).glyph == "[" && take(buffer.at({23, 0})).glyph == "]" &&
          take(buffer.at({10, 0})).glyph == "S" &&
          take(buffer.at({10, 0})).style.foreground == RgbColor{0x12, 0x34, 0x56},
        "allocated ASCII button contour and centered caption paint resolved style");
  take(router->invoke(first, {Action::ACTIVATE}));
  take(fixture.styles.replace(turboTheme()));
  take(router->invoke(first, {Action::ACTIVATE}));
  check(activations == 2, "theme switches do not replace or invoke actions");
  take(syncControl(*fixture.tree, first, first));
  buffer = paint(fixture, first);
  check(take(buffer.at({6, 0})).glyph == "S" && take(buffer.at({6, 0})).style == readStyle(fixture, first).focused,
        "focused state drives the centered caption paint");
  take(fixture.tree->setEnabled(first, false));
  take(syncControl(*fixture.tree, first, first));
  buffer = paint(fixture, first);
  check(take(buffer.at({6, 0})).glyph == "S" && take(buffer.at({6, 0})).style == readStyle(fixture, first).disabled,
        "disabled state drives the centered caption paint");

  std::thread foreign([&] {
    auto result = fixture.styles.refresh();

    check(!result && result.error().cause == TreeError::WRONG_THREAD, "style mutation checks UI affinity");
  });

  foreign.join();
  take(fixture.tree->remove(second));
  take(fixture.styles.refresh());
  check(!fixture.styles.bind(second, {"CheckBox", "", {}}), "stale target cannot be rebound by slot reuse");
}

class CustomDefaults : public Widget {
public:
  WidgetTree *tree{};
  Node<Widget> target;
  StyleEngine *engine{};
  bool fail{};
  bool allocationFailure{};
  mutable bool mutationRejected{};
  mutable bool reentryRejected{};

  ComputedStyle styleDefaults() const override {
    auto mutation = tree->remove(target);
    auto reentry = engine->refresh();

    mutationRejected = !mutation && mutation.error() == TreeError::WOULD_BLOCK;
    reentryRejected = !reentry && reentry.error().cause == TreeError::WOULD_BLOCK;

    if (allocationFailure) {
      throw std::bad_alloc();
    }

    if (fail) {
      throw std::runtime_error("custom defaults failed");
    }

    return {};
  }
};

class CountedButton : public Button {
public:
  CountedButton() : Button(take(GraphemeText::from("Counted"))) {
  }

  ComputedStyle styleDefaults() const override {
    ++calls;

    return Control::styleDefaults();
  }

  mutable int calls{};
};

void paintUsesSnapshot() {
  Fixture fixture;
  auto button = take(fixture.tree->emplace<CountedButton>(fixture.root));

  take(fixture.styles.bind(button, {"Button", "", {}}));

  int calls{};

  take(fixture.tree->read(button, [&](const CountedButton &widget) {
    calls = widget.calls;
  }));
  auto frame = paint(fixture, button);

  take(fixture.tree->read(button, [&](const CountedButton &widget) {
    check(widget.calls == calls, "paint consumes staged style without calling custom defaults again");
  }));
}

void customAtomicity() {
  Fixture fixture;
  auto first = take(fixture.tree->emplace<Label>(fixture.root, take(GraphemeText::from("A"))));
  auto custom = take(fixture.tree->emplace<CustomDefaults>(fixture.root));

  take(fixture.tree->edit(custom, [&](CustomDefaults &widget) {
    widget.tree = fixture.tree.get();
    widget.target = first;
    widget.engine = &fixture.styles;
  }));
  take(fixture.styles.bind(first, {"Label", "", {}}));
  take(fixture.styles.bind(custom, {"Custom", "", {}}));
  take(fixture.styles.replace(modernTheme()));
  take(fixture.tree->consumeFrameRequest());

  const auto old = readStyle(fixture, first);
  const auto revision = fixture.styles.revision();

  take(fixture.tree->read(custom, [&](const CustomDefaults &widget) {
    check(widget.mutationRejected && widget.reentryRejected, "custom defaults execute under mutation/reentry guard");
  }));
  take(fixture.tree->edit(custom, [](CustomDefaults &widget) {
    widget.fail = true;
  }));

  auto rejected = fixture.styles.replace(turboTheme());

  check(!rejected && rejected.error().cause == TreeError::CALLBACK_FAILED && fixture.styles.revision() == revision &&
          readStyle(fixture, first) == old && take(fixture.tree->consumeFrameRequest()) == Invalidation::NONE,
        "throwing later custom defaults leaves earlier staged widget and invalidation untouched");
  take(fixture.tree->edit(custom, [](CustomDefaults &widget) {
    widget.allocationFailure = true;
  }));
  rejected = fixture.styles.refresh();
  check(!rejected && rejected.error().cause == TreeError::NO_MEMORY && readStyle(fixture, first) == old,
        "allocation failure in staging leaves prior style intact");
}

void batchTransactions() {
  Fixture fixture;
  auto first = take(fixture.tree->emplace<CountedButton>(fixture.root));
  auto second = take(fixture.tree->emplace<CountedButton>(fixture.root));
  const std::array<StyleRegistration, 2> registrations{{{first, {.type = "Button"}}, {second, {.type = "Button"}}}};
  const auto revision = fixture.styles.revision();

  take(fixture.styles.bindBatch(registrations));

  check(fixture.styles.revision() == revision + 1, "batch commits a single revision");
  take(fixture.tree->read(first, [](const CountedButton &widget) {
    check(widget.calls == 1, "batch recomputes each widget exactly once");
  }));

  take(fixture.styles.replace(modernTheme()));
  check(readStyle(fixture, first) == readStyle(fixture, second), "batch registrations participate in theme updates");
  take(fixture.styles.replacePss("#primary { min-width: 17; }"));

  const std::array<StyleRegistration, 1> update{{{first, {.type = "Button", .id = "primary"}}}};

  take(fixture.styles.bindBatch(update));
  check(readStyle(fixture, first).minWidth == 17 && readStyle(fixture, second).minWidth != 17,
        "batch upserts existing metadata without changing other registrations");

  const auto committedRevision = fixture.styles.revision();
  const std::array<StyleRegistration, 2> duplicate{{{first, {.id = "new"}}, {first, {.id = "other"}}}};
  auto rejected = fixture.styles.bindBatch(duplicate);

  check(!rejected && rejected.error().cause == TreeError::INVALID_ARGUMENT &&
          fixture.styles.revision() == committedRevision && readStyle(fixture, first).minWidth == 17,
        "duplicate batch targets leave registry and values unchanged");

  take(fixture.tree->remove(second));
  rejected = fixture.styles.bindBatch(registrations);
  check(!rejected && rejected.error().cause == TreeError::STALE_NODE &&
          fixture.styles.revision() == committedRevision && readStyle(fixture, first).minWidth == 17,
        "late stale target does not publish earlier metadata");

  auto custom = take(fixture.tree->emplace<CustomDefaults>(fixture.root));

  take(fixture.tree->edit(custom, [&](CustomDefaults &widget) {
    widget.tree = fixture.tree.get();
    widget.target = first;
    widget.engine = &fixture.styles;
    widget.fail = true;
  }));

  const std::array<StyleRegistration, 2> throwing{{{first, {.type = "Button"}}, {custom, {.type = "Custom"}}}};

  take(fixture.tree->consumeFrameRequest());
  rejected = fixture.styles.bindBatch(throwing);
  check(!rejected && rejected.error().cause == TreeError::CALLBACK_FAILED &&
          fixture.styles.revision() == committedRevision && readStyle(fixture, first).minWidth == 17 &&
          take(fixture.tree->consumeFrameRequest()) == Invalidation::NONE,
        "late defaults failure rolls back whole batch including invalidation");
  take(fixture.tree->read(custom, [](const CustomDefaults &widget) {
    check(!widget.computedStyle(), "failed batch does not publish a new widget style");
  }));
  take(fixture.styles.refresh());
  check(readStyle(fixture, first).minWidth == 17, "failed metadata is absent from subsequent refresh");
}

class OrderedDefaults final : public Widget {
public:
  OrderedDefaults(int tag, std::vector<int> &order) : tag_(tag), order_(order) {
  }

  ComputedStyle styleDefaults() const override {
    order_.push_back(tag_);

    return {};
  }

private:
  int tag_;
  std::vector<int> &order_;
};

void batchIdentityAndOrder() {
  std::vector<int> order;
  Fixture fixture;
  auto first = take(fixture.tree->emplace<OrderedDefaults>(fixture.root, 1, order));
  auto second = take(fixture.tree->emplace<OrderedDefaults>(fixture.root, 2, order));
  auto third = take(fixture.tree->emplace<OrderedDefaults>(fixture.root, 3, order));
  const std::array initial{StyleRegistration{second, {.id = "second"}}, StyleRegistration{first, {.id = "first"}}};

  take(fixture.styles.bindBatch(initial));
  check(order == std::vector{2, 1}, "initial defaults follow registration order, not slot order");
  order.clear();
  take(fixture.styles.replacePss("#changed {min-width: 13;} #new {min-width: 19;}"));
  order.clear();

  const std::array mixed{StyleRegistration{third, {.id = "new"}}, StyleRegistration{first, {.id = "changed"}},
                         StyleRegistration{second, {.id = "second"}}};

  take(fixture.styles.bindBatch(mixed));
  check(order == std::vector{2, 1, 3}, "updates keep prior order and insertions append in input order");
  check(readStyle(fixture, first).minWidth == 13 && readStyle(fixture, third).minWidth == 19 &&
          readStyle(fixture, second).minWidth == 0,
        "mixed batch maps each metadata update to its own identity");
  take(fixture.tree->remove(second));

  auto reused = take(fixture.tree->emplace<OrderedDefaults>(fixture.root, 4, order));

  check(reused.id().slot == second.id().slot && reused.id().generation != second.id().generation,
        "fixture reuses the removed slot with a different generation");
  order.clear();
  take(fixture.styles.bindBatch(std::array{StyleRegistration{reused, {.id = "new"}}}));
  check(order == std::vector{1, 3, 4}, "stale binding is pruned and replacement appends as a new identity");
  take(fixture.tree->consumeFrameRequest());
  order.clear();

  const auto revision = fixture.styles.revision();
  const std::array duplicateBeforeStale{StyleRegistration{first, {}}, StyleRegistration{first, {}},
                                        StyleRegistration{second, {}}};
  auto rejected = fixture.styles.bindBatch(duplicateBeforeStale);

  check(!rejected && rejected.error().cause == TreeError::INVALID_ARGUMENT,
        "earlier duplicate wins over later stale target");

  const std::array staleBeforeDuplicate{StyleRegistration{second, {}}, StyleRegistration{first, {}},
                                        StyleRegistration{first, {}}};

  rejected = fixture.styles.bindBatch(staleBeforeDuplicate);
  check(!rejected && rejected.error().cause == TreeError::STALE_NODE, "earlier stale target wins over later duplicate");
  check(order.empty() && fixture.styles.revision() == revision &&
          take(fixture.tree->consumeFrameRequest()) == Invalidation::NONE && readStyle(fixture, first).minWidth == 13 &&
          readStyle(fixture, reused).minWidth == 19,
        "validation failures call no defaults and preserve styles, revision and invalidation");

  allocation_test::remaining = 0;
  rejected = fixture.styles.bindBatch(duplicateBeforeStale);
  allocation_test::remaining = -1;

  check(!rejected && rejected.error().cause == TreeError::INVALID_ARGUMENT,
        "allocation pressure does not mask an earlier duplicate argument");

  const std::array liveBeforeStale{StyleRegistration{first, {}}, StyleRegistration{second, {}}};

  allocation_test::remaining = 0;
  rejected = fixture.styles.bindBatch(liveBeforeStale);
  allocation_test::remaining = -1;

  check(!rejected && rejected.error().cause == TreeError::STALE_NODE,
        "allocation pressure does not mask a stale argument after a live target");
}

void batchBudgetAndAllocation() {
  Fixture fixture;
  StyleEngine styles(*fixture.tree, 2);
  auto first = take(fixture.tree->emplace<Widget>(fixture.root));
  auto second = take(fixture.tree->emplace<Widget>(fixture.root));
  auto third = take(fixture.tree->emplace<Widget>(fixture.root));
  const std::array<StyleRegistration, 2> initial{{{first, {.type = "Widget"}}, {second, {.type = "Widget"}}}};

  take(styles.bindBatch(initial));

  const std::array<StyleRegistration, 2> replacement{{{first, {.id = "updated"}}, {third, {.type = "Widget"}}}};
  auto rejected = styles.bindBatch(replacement);

  check(!rejected && rejected.error().cause == TreeError::NODE_LIMIT && styles.revision() == 1,
        "over-budget batch retains all previous bindings");
  take(fixture.tree->remove(second));
  take(fixture.tree->consumeFrameRequest());

  const auto revision = styles.revision();
  const auto previous = readStyle(fixture, first);
  int failuresSeen{};
  bool committed{};

  for (std::ptrdiff_t budget = 0; budget < 160 && !committed; ++budget) {
    allocation_test::remaining = budget;

    auto result = styles.bindBatch(replacement);

    allocation_test::remaining = -1;

    if (result) {
      committed = true;
    } else {
      ++failuresSeen;
      check(result.error().cause == TreeError::NO_MEMORY && styles.revision() == revision &&
              readStyle(fixture, first) == previous && take(fixture.tree->consumeFrameRequest()) == Invalidation::NONE,
            "mixed batch allocation failures preserve revision, styles and invalidation");
      take(fixture.tree->read(third, [](const Widget &widget) {
        check(!widget.computedStyle(), "failed insertion publishes no style to the new target");
      }));
    }
  }

  check(committed && failuresSeen >= 2 && styles.revision() == revision + 1,
        "batch allocation sweep reaches one complete commit");
  check(styles.revision() == 2, "batch prunes stale bindings before enforcing capacity");

  const auto committedRevision = styles.revision();
  bool wrongThread{};
  std::thread worker([&] {
    auto result = styles.bindBatch(replacement);

    wrongThread = !result && result.error().cause == TreeError::WRONG_THREAD;
  });

  worker.join();
  check(wrongThread && styles.revision() == committedRevision, "batch rejects wrong-thread calls before staging");
  take(fixture.tree->frame([&] {
    auto result = styles.bindBatch(replacement);

    check(!result && result.error().cause == TreeError::WOULD_BLOCK && styles.revision() == committedRevision,
          "batch rejects frame-time calls before staging");
  }));
  take(styles.bindBatch({}));
  check(styles.revision() == committedRevision + 1, "empty batch performs one ordinary refresh");
}

struct Page : ModelSnapshot<int> {
  std::vector<ModelRow<int>> rows{{{1, 1}, 7}, {{2, 1}, 8}};

  Page() : ModelSnapshot(1, 2) {
  }

  ModelRows<int> read(RowRange range) const override {
    return {RangeState::READY, std::span(rows).subspan(static_cast<std::size_t>(range.first), range.count), {}};
  }
};

void adaptedPaletteVariants() {
  struct PaletteCase {
    const char *name;
    StyleSheet (*create)();
    ThemeTokens colors;
  };

  // The following expected palettes retain Textual MIT attribution from the file header.
  // Pinned RGB values are independent expectations for the public factories.
  const std::array palettes{PaletteCase{"Nord",
                                        nordTheme,
                                        {{0xD8, 0xDE, 0xE9},
                                         {0x2E, 0x34, 0x40},
                                         {0x88, 0xC0, 0xD0},
                                         {0x81, 0xA1, 0xC1},
                                         {0x43, 0x4C, 0x5E},
                                         {0xB4, 0x8E, 0xAD}}},
                            PaletteCase{"Gruvbox",
                                        gruvboxTheme,
                                        {{0xFB, 0xF1, 0xC7},
                                         {0x28, 0x28, 0x28},
                                         {0x85, 0xA5, 0x98},
                                         {0xA8, 0x9A, 0x85},
                                         {0x50, 0x49, 0x45},
                                         {0xFA, 0xBD, 0x2F}}},
                            PaletteCase{"Tokyo Night",
                                        tokyoNightTheme,
                                        {{0xA9, 0xB1, 0xD6},
                                         {0x1A, 0x1B, 0x26},
                                         {0xBB, 0x9A, 0xF7},
                                         {0x7A, 0xA2, 0xF7},
                                         {0x41, 0x48, 0x68},
                                         {0xFF, 0x9E, 0x64}}},
                            PaletteCase{"Catppuccin Latte",
                                        catppuccinLatteTheme,
                                        {{0x4C, 0x4F, 0x69},
                                         {0xEF, 0xF1, 0xF5},
                                         {0x88, 0x39, 0xEF},
                                         {0xDC, 0x8A, 0x78},
                                         {0xCC, 0xD0, 0xDA},
                                         {0xFE, 0x64, 0x0B}}}};

  for (const auto &palette : palettes) {
    const auto failuresBefore = failures;
    const auto &colors = palette.colors;
    const auto style = resolveStyle(palette.create(), {.type = "Table"});

    check(style.normal == CellStyle{colors.foreground, colors.background}, "palette normal colors match source");
    check(style.focused == CellStyle{colors.background, colors.accent, true}, "palette focus reverses primary colors");
    check(style.disabled == CellStyle{colors.muted, colors.background}, "palette disabled uses secondary color");
    check(style.selected == CellStyle{colors.foreground, colors.selection, true}, "palette selection uses panel color");
    check(style.header == CellStyle{colors.heading, colors.background, true}, "palette header uses source accent");
    check(style.caret == CellStyle{colors.accent, colors.background}, "palette caret reverses focused field");
    check(style.minWidth == 0, "palette replacement does not introduce a layout metric");
    const auto &frame = style.frame[static_cast<std::size_t>(StyleState::FOCUSED) - 1];
    const CellStyle frameStyle{colors.accent, colors.background, true};

    check(frame.line == frameStyle && frame.title == frameStyle && frame.ends == frameStyle,
          "focused frame parts use this palette's accent and background without action fill");
    const auto &scrollbar = style.scrollbar[static_cast<std::size_t>(StyleState::FOCUSED) - 1];

    check(scrollbar.track == frameStyle && scrollbar.thumb == frameStyle && scrollbar.ends == frameStyle &&
            scrollbar.corner == frameStyle,
          "focused scrollbar parts use accent glyphs on the unchanged surface");

    if (failures != failuresBefore) {
      std::cerr << "Palette: " << palette.name << '\n';
    }
  }
}

void focusedLogRetainsTextSurface() {
  constexpr auto FOCUSED_INDEX = static_cast<std::size_t>(StyleState::FOCUSED) - 1;

  for (const auto &theme :
       {modernTheme(), turboTheme(), nordTheme(), gruvboxTheme(), tokyoNightTheme(), catppuccinLatteTheme()}) {
    const auto log = resolveStyle(theme, {.type = "LogView"});
    const auto control = resolveStyle(theme, {.type = "Control"});
    const auto button = resolveStyle(theme, {.type = "Button"});

    check(log.focused.foreground == log.normal.foreground && log.focused.background == log.normal.background &&
            !log.focused.bold,
          "focused LogView retains the readable text surface without action fill");
    check(log.disabled == control.disabled && log.selected == control.selected,
          "LogView focus appearance does not change disabled or selected theme states");
    check(log.frame[FOCUSED_INDEX] == control.frame[FOCUSED_INDEX] &&
            log.scrollbar[FOCUSED_INDEX] == control.scrollbar[FOCUSED_INDEX],
          "LogView retains the theme focus accent on its frame and scrollbar");
    check(button.focused == control.focused && button.focused.background != button.normal.background,
          "action controls retain their existing focused action fill");

    auto customized = theme;
    StyleRule override;

    override.selector.type = "LogView";
    override.selector.state = StyleState::FOCUSED;
    override.declarations.background = RgbColor{0x12, 0x34, 0x56};
    customized.rules.push_back(std::move(override));
    check(resolveStyle(customized, {.type = "LogView"}).focused.background == RgbColor{0x12, 0x34, 0x56},
          "an explicit focused LogView override remains customizable");
  }
}

void focusedTextAreaRetainsTextSurfaceAndCaret() {
  constexpr auto FOCUSED_INDEX = static_cast<std::size_t>(StyleState::FOCUSED) - 1;

  for (const auto &theme :
       {modernTheme(), turboTheme(), nordTheme(), gruvboxTheme(), tokyoNightTheme(), catppuccinLatteTheme()}) {
    const auto area = resolveStyle(theme, {.type = "TextArea", .control = true});
    const auto ordinary = resolveStyle(theme, {.type = "Control", .control = true});

    check(area.focused.foreground == area.normal.foreground && area.focused.background == area.normal.background &&
            !area.focused.bold,
          "focused TextArea keeps the readable text surface in every built-in palette");
    check(area.disabled == ordinary.disabled && area.selected == ordinary.selected &&
            area.frame[FOCUSED_INDEX] == ordinary.frame[FOCUSED_INDEX],
          "TextArea keeps disabled/selection behavior and focused frame chrome");

    auto customized = theme;
    StyleRule override;

    override.selector.type = "TextArea";
    override.selector.state = StyleState::FOCUSED;
    override.declarations.background = RgbColor{0x12, 0x34, 0x56};
    customized.rules.push_back(std::move(override));
    check(resolveStyle(customized, {.type = "TextArea", .control = true}).focused.background == RgbColor{0x12, 0x34, 0x56},
          "application TextArea focus styling can override the default reading surface");

    Fixture fixture;
    auto document = std::shared_ptr<FiniteTextDocument>(take(FiniteTextDocument::create("Portals\n")));
    auto editor = take(fixture.tree->emplace<TextArea>(fixture.root, document));

    take(fixture.styles.bind(editor, {.type = "TextArea", .control = true}));
    take(fixture.styles.replace(theme));

    for (const std::size_t position : {5u, 8u}) {
      take(fixture.tree->edit(editor, [&](TextArea &widget) {
        check(widget.sync(true, true).hasValue(), "finite text preparation succeeds before themed paint");
        check(widget.command(TextAreaCommand::SELECT, {}, false, TextSelection{position, position}).hasValue(),
              "caret selection remains on source grapheme boundaries");
      }));
      const auto buffer = paint(fixture, editor, {16, 3});
      const auto cell = position == 5 ? 5u : 16u;

      for (const auto mode : {ColorMode::TRUE_COLOR, ColorMode::ANSI16}) {
        test_support::VtOracle terminal(16, 3);

        terminal.feed(take(encodeDiff(nullptr, buffer, 8192, mode)));

        const auto snapshot = terminal.snapshot();
        const auto &caret = snapshot.cells[cell].style;
        const auto &body = snapshot.cells[0].style;

        check(caret.background != body.background && caret.foreground != caret.background,
              "TextArea caret contrasts on a glyph and an empty final line in both color modes");
      }
    }
  }
}

void focusedEditorCaretIsVisible() {
  for (const auto &theme :
       {modernTheme(), turboTheme(), nordTheme(), gruvboxTheme(), tokyoNightTheme(), catppuccinLatteTheme()}) {
    Fixture fixture;
    auto editor = take(fixture.tree->emplace<LineEdit>(fixture.root));
    auto router = take(EventRouter::create(*fixture.tree));
    std::shared_ptr<Property<std::string>> model =
      take(Property<std::string>::create(*fixture.tree, fixture.root, "Portals", Invalidation::PAINT));
    auto binding = take(bindLineEdit(*fixture.tree, *router, editor, model, [](LineEditResult) {
    }));

    take(fixture.styles.bind(editor, {.type = "Control"}));
    take(fixture.styles.replace(theme));
    take(router->setFocus(editor));
    take(binding.sync(take(router->focused())));
    take(router->dispatch(KeyEvent{InputKey::LEFT, 0, {}, KeyAction::PRESS}));
    take(router->dispatch(KeyEvent{InputKey::LEFT, 0, {}, KeyAction::PRESS}));

    // Exercise the reported 'l' position and the blank insertion cell after the draft.
    for (const auto position : {5, 7}) {
      if (position == 7) {
        take(router->dispatch(KeyEvent{InputKey::END, 0, {}, KeyAction::PRESS}));
      }

      auto buffer = paint(fixture, editor, {16, 1});

      for (const auto mode : {ColorMode::TRUE_COLOR, ColorMode::ANSI16}) {
        test_support::VtOracle terminal(16, 1);

        terminal.feed(take(encodeDiff(nullptr, buffer, 4096, mode)));

        const auto snapshot = terminal.snapshot();
        const auto &caret = snapshot.cells[position].style;
        const auto &field = snapshot.cells[4].style;

        check(caret.background != field.background && caret.foreground != caret.background,
              "focused editor caret contrasts with field and text in every built-in theme and color mode");
      }
    }
  }
}

void viewsAndEditor() {
  Fixture fixture;
  auto model = take(Model<int>::create(*fixture.tree, fixture.root, std::make_shared<Page>()));
  std::vector<TableColumn<int>> columns{{{1, 1}, take(GraphemeText::from("Value")), 8, [](const int &value) {
                                           return take(GraphemeText::from(std::to_string(value)));
                                         }}};
  auto table =
    take(fixture.tree->emplace<VirtualTable<int>>(fixture.root, take(model->openRange()), std::move(columns)));
  auto list =
    take(fixture.tree->emplace<VirtualList<int>>(fixture.root, take(model->openRange()), [](const ModelRow<int> &row) {
      return take(GraphemeText::from(std::to_string(row.value)));
    }));
  auto editor = take(fixture.tree->emplace<LineEdit>(fixture.root));
  auto router = take(EventRouter::create(*fixture.tree));
  std::shared_ptr<Property<std::string>> textModel =
    take(Property<std::string>::create(*fixture.tree, fixture.root, std::string("Edit"), Invalidation::PAINT));
  auto editorBinding = take(bindLineEdit(*fixture.tree, *router, editor, textModel, [](LineEditResult) {
  }));

  take(editorBinding.sync({}));

  take(fixture.styles.bind(table, {"Table", "", {}}));
  take(fixture.styles.bind(list, {"List", "", {}}));
  take(fixture.styles.bind(editor, {"LineEdit", "", {}}));
  take(fixture.styles.replace(turboTheme()));
  take(setVirtualTableSelection(*fixture.tree, table, RowId{1, 1}));
  take(setVirtualListSelection(*fixture.tree, list, RowId{1, 1}));
  take(prepareVirtualTable(*fixture.tree, table, take(model->pin()), {16, 3}));
  take(prepareVirtualList(*fixture.tree, list, take(model->pin()), {16, 3}));

  auto tableBuffer = paint(fixture, table);
  auto listBuffer = paint(fixture, list);
  auto editorBuffer = paint(fixture, editor);

  check(take(tableBuffer.at({0, 0})).style == readStyle(fixture, table).header &&
          take(tableBuffer.at({0, 1})).style == readStyle(fixture, table).selected &&
          take(tableBuffer.at({0, 2})).style == readStyle(fixture, table).normal,
        "real table header/selected/body paints use resolved states");
  check(take(listBuffer.at({0, 0})).style == readStyle(fixture, list).selected,
        "real virtual list paints selected state without model reformatting");
  check(take(editorBuffer.at({0, 0})).style == readStyle(fixture, editor).normal,
        "real editor paints theme without changing draft");
  check(!take(tableBuffer.at({0, 1})).style.italic && !take(listBuffer.at({0, 0})).style.italic,
        "themed table and list selection do not inherit the neutral italic fallback");

  take(router->setFocus(editor));
  take(router->invoke(editor, {Action::MOVE_HOME}));
  take(router->invoke(editor, {Action::MOVE_RIGHT, {.shift = true}}));
  take(router->invoke(editor, {Action::MOVE_RIGHT, {.shift = true}}));
  take(editorBinding.sync(take(router->focused())));
  editorBuffer = paint(fixture, editor);
  check(!take(editorBuffer.at({0, 0})).style.italic &&
          take(editorBuffer.at({0, 0})).style == readStyle(fixture, editor).selected,
        "themed editor selected non-caret text is upright");

  take(fixture.styles.replace(modernTheme()));
  tableBuffer = paint(fixture, table);
  check(take(tableBuffer.at({0, 0})).style == readStyle(fixture, table).header,
        "paint-only theme update needs no new table model preparation");
  check(!take(tableBuffer.at({0, 1})).style.italic, "selection remains upright after switching themes");

  take(fixture.styles.enableLayers());
  const auto overrides = take(parsePss(":selected { italic: true; }"));

  take(fixture.styles.addLayer(StyleTier::APPLICATION, "selected-italic", overrides));
  tableBuffer = paint(fixture, table);
  listBuffer = paint(fixture, list);
  editorBuffer = paint(fixture, editor);
  check(take(tableBuffer.at({0, 1})).style.italic && take(listBuffer.at({0, 0})).style.italic &&
          take(editorBuffer.at({0, 0})).style.italic,
        "explicit higher-priority PSS can opt selected table, list and editor text into italic");
}

class PartialOutput : public FrameOutput {
public:
  std::string pending;
  std::string delivered;
  test_support::VtOracle terminal{1, 1};

  std::expected<void, TerminalError> submit(std::string bytes) override {
    pending = std::move(bytes);

    return {};
  }

  TerminalWrite flush(TerminalDeadline, std::stop_token) override {
    const auto count = std::min<std::size_t>(3, pending.size());

    terminal.feed(std::string_view(pending).substr(0, count));
    delivered.append(pending, 0, count);
    pending.erase(0, count);

    return {pending.empty() ? TerminalStatus::PROGRESS : TerminalStatus::DEADLINE, count, pending.size(), {}};
  }
};

void allocationRollback() {
  Fixture fixture;
  auto button = take(fixture.tree->emplace<Button>(fixture.root, take(GraphemeText::from("A"))));

  take(fixture.styles.bind(button, {"Button", "save", {"primary"}}));
  take(fixture.styles.replace(modernTheme()));
  take(fixture.tree->consumeFrameRequest());

  const auto old = readStyle(fixture, button);
  const auto revision = fixture.styles.revision();
  bool completed{};
  int failuresObserved{};

  for (int budget = 0; budget < 256; ++budget) {
    allocation_test::remaining = budget;

    auto result = fixture.styles.replacePss("* {foreground: #ffffff;} Button.primary#save {min-width: 12;}");

    allocation_test::remaining = -1;

    if (result) {
      completed = true;

      break;
    }

    ++failuresObserved;
    check(result.error().cause == TreeError::NO_MEMORY, "injected allocation failure is an observable style error");
    check(fixture.styles.revision() == revision && readStyle(fixture, button) == old &&
            take(fixture.tree->consumeFrameRequest()) == Invalidation::NONE,
          "every failed allocation preserves revision, style and invalidation");
  }

  check(completed && failuresObserved != 0, "allocation sweep reaches a complete atomic commit");
  std::cout << "Allocation sweep: budgets 0.." << failuresObserved - 1
            << " returned NO_MEMORY without mutation; commit at budget " << failuresObserved << '\n';
}

void ansiOutput() {
  auto makeFrame = [](RgbColor foreground, RgbColor background) {
    auto buffer = take(CellBuffer::from({1, 1}));
    auto glyph = take(GraphemeText::from("x"));

    take(buffer.put({}, glyph, 0, {foreground, background}));

    return buffer;
  };
  auto old = makeFrame({255, 255, 85}, {0, 0, 170});
  auto next = makeFrame({85, 255, 255}, {255, 85, 255});
  auto full = take(encodeDiff(nullptr, old, 4096, ColorMode::ANSI16));
  auto delta = take(encodeDiff(&old, next, 4096, ColorMode::ANSI16));

  check(full.find(";93;44m") != std::string::npos && delta.find(";96;105m") != std::string::npos,
        "ANSI16 uses actual ordinary and bright SGR codes in full and incremental output");
  check(full.find("38;2") == std::string::npos && delta.find("48;2") == std::string::npos,
        "ANSI16 never emits true-color SGR");
  check(take(encodeDiff(nullptr, old)).find("38;2;255;255;85") != std::string::npos,
        "default encoder remains true color");
  check(take(encodeDiff(&old, old, 4096, ColorMode::ANSI16)).empty(), "unchanged ANSI16 frame has no output");

  test_support::VtOracle fullOracle(1, 1);
  test_support::VtOracle incrementalOracle(1, 1);

  fullOracle.feed(take(encodeDiff(nullptr, next, 4096, ColorMode::ANSI16)));
  incrementalOracle.feed(full);
  incrementalOracle.feed(delta);
  check(fullOracle.snapshot() == incrementalOracle.snapshot(),
        "independent oracle agrees for full and incremental ANSI16");
  check(fullOracle.snapshot().cells[0].style.foreground == RgbColor{85, 255, 255} &&
          fullOracle.snapshot().cells[0].style.background == RgbColor{255, 85, 255},
        "oracle observes intended palette colors, not just syntactically plausible SGR");

  PartialOutput output;
  FrameWriterLimits limits;

  limits.colorMode = ColorMode::ANSI16;
  FrameWriter writer(output, limits);

  take(writer.submit(std::move(old)));

  while (writer.pending()) {
    auto result = writer.flush(TerminalDeadline::max());

    check(!result.error, "partial ANSI16 output remains retryable");
  }

  check(output.delivered == full && writer.committedFrame(), "partial output commits only complete ANSI16 transaction");
  output.delivered.clear();
  take(writer.submit(std::move(next)));

  while (writer.pending()) {
    (void)writer.flush(TerminalDeadline::max());
  }

  check(output.delivered == delta, "writer retains ANSI16 mode for subsequent incremental frames");
  check(output.terminal.snapshot() == fullOracle.snapshot(),
        "partial output reaches the same independently observed screen");
}

void typeLineageMatchingAndValidation() {
  const StyleTarget legacy{"CheckBox", "flag", {"accent"}, true};

  check(legacy.baseTypes.empty(), "legacy aggregate prefix leaves the additive lineage empty");

  StyleTarget target{
    .type = "ThreeState", .id = "flag", .classes = {"accent"}, .control = true, .baseTypes = {"CheckBox"}};
  const auto sheet = take(parsePss("Control { background: #010203; }"
                                   "ThreeState { foreground: #010000; italic: true; }"
                                   "CheckBox { foreground: #020000; bold: true; }"
                                   "#flag { underline: true; }"));
  const auto resolved = resolveStyle(sheet, target);

  check(resolved.normal.background == RgbColor{1, 2, 3} && resolved.normal.foreground == RgbColor{2, 0, 0} &&
          resolved.normal.bold && resolved.normal.italic && resolved.normal.underline,
        "base, derived, generic Control and id selectors combine with ordinary source order");
  const auto reversed = take(parsePss("CheckBox { foreground: #020000; } ThreeState { foreground: #010000; }"));

  check(resolveStyle(reversed, target).normal.foreground == RgbColor{1, 0, 0},
        "derived and base type selectors have equal specificity in either source order");
  target.type = "CustomFlag";
  target.baseTypes = {"ThreeState", "CheckBox"};
  check(resolveStyle(sheet, target) == resolved, "an owning named variant keeps its complete natural ancestry");

  StyleTarget deepest{.type = "Derived"};

  for (std::size_t index = 0; index < MAX_STYLE_BASE_TYPES; ++index) {
    deepest.baseTypes.push_back("Base" + std::to_string(index));
  }

  check(validateStyleTarget(deepest).has_value(), "the exact maximum ancestor depth is valid");
  check(resolveStyle(take(parsePss("Base31 { bold: true; }")), deepest).normal.bold,
        "the last permitted ancestor participates in ordinary type matching");
  deepest.baseTypes.push_back("OneTooMany");

  const ComputedStyle defaults{.minWidth = 7};

  check(!validateStyleTarget(deepest) && resolveStyle(sheet, deepest, defaults) == defaults,
        "excess depth has a typed validator failure and leaves metadata preview defaults intact");

  for (const auto &invalid :
       std::array{StyleTarget{.type = "Derived", .baseTypes = {""}}, StyleTarget{.type = "Derived", .baseTypes = {"*"}},
                  StyleTarget{.type = "Derived", .baseTypes = {"Derived"}},
                  StyleTarget{.type = "Derived", .baseTypes = {"Base", "Base"}}, StyleTarget{.baseTypes = {"Base"}},
                  StyleTarget{.type = "*", .baseTypes = {"Base"}}}) {
    auto checked = validateStyleTarget(invalid);

    check(!checked && checked.error().cause == TreeError::INVALID_ARGUMENT,
          "empty, wildcard, duplicate, self and nonconcrete lineage metadata are rejected");
  }
}

void typeLineageAdmissionAndOwnership() {
  Fixture fixture;
  const auto node = take(fixture.tree->emplace<Label>(fixture.root, take(GraphemeText::from("lineage"))));
  auto target = StyleTarget{.type = "ThreeState", .baseTypes = {"CheckBox"}};

  take(fixture.styles.replace(take(parsePss("CheckBox { bold: true; } Label { italic: true; }"))));
  take(fixture.styles.bind(node, target));
  target.type = "Changed";
  target.baseTypes.front() = "ChangedBase";
  take(fixture.styles.replace(take(parsePss("CheckBox { bold: true; }"))));
  check(readStyle(fixture, node).normal.bold, "style bindings retain owning ancestor strings independently of input");
  take(fixture.tree->consumeFrameRequest());

  const auto before = readStyle(fixture, node);
  const auto revision = fixture.styles.revision();
  const std::array batch{StyleRegistration{node, {.type = "Label"}},
                         StyleRegistration{fixture.root, {.type = "Bad", .baseTypes = {"Base", "Base"}}}};
  auto rejected = fixture.styles.bindBatch(batch);

  check(!rejected && rejected.error().cause == TreeError::INVALID_ARGUMENT,
        "one invalid ancestor chain rejects the entire style registration batch");
  check(readStyle(fixture, node) == before && fixture.styles.revision() == revision &&
          take(fixture.tree->consumeFrameRequest()) == Invalidation::NONE,
        "invalid lineage preserves computed styles, bindings, revision and frame requests");

  allocation_test::remaining = 0;
  rejected = fixture.styles.bindBatch(batch);
  allocation_test::remaining = -1;

  check(!rejected && rejected.error().cause == TreeError::INVALID_ARGUMENT,
        "allocation pressure does not mask a later invalid ancestor argument");

  const std::array replacement{StyleRegistration{
    node,
    {.type = "NamedLongVariantWhoseTypeIsOwned", .baseTypes = {"CheckBox", "LongOwnedAncestorWhoseCopyAllocates"}}}};
  bool committed{};
  int failuresSeen{};

  for (std::ptrdiff_t budget = 0; budget < 160 && !committed; ++budget) {
    allocation_test::remaining = budget;
    auto result = fixture.styles.bindBatch(replacement);
    allocation_test::remaining = -1;

    if (result) {
      committed = true;

      continue;
    }

    ++failuresSeen;
    check(result.error().cause == TreeError::NO_MEMORY && fixture.styles.revision() == revision &&
            readStyle(fixture, node) == before && take(fixture.tree->consumeFrameRequest()) == Invalidation::NONE,
          "ancestor-copy allocation rejection preserves the original transaction state");
  }

  check(committed && failuresSeen > 0 && readStyle(fixture, node).normal.bold,
        "owning lineage admits after all staged allocation points succeed");
}

void literalStorageNoAllocation() {
  static_assert(std::is_aggregate_v<ComputedStyle>);
  static_assert(std::is_nothrow_default_constructible_v<ComputedStyle>);
  static_assert(std::is_nothrow_copy_constructible_v<ComputedStyle>);
  static_assert(std::is_nothrow_copy_assignable_v<ComputedStyle>);
  static_assert(std::is_nothrow_move_constructible_v<ComputedStyle>);
  const auto sheet = take(parsePss("ScrollBar{scrollbar-vertical-track-glyph:'.';}"));
  const StyleTarget target{"ScrollBar", "", {}};
  const auto engaged = resolveStyle(sheet, target);
  const ComputedStyle absent{.minWidth = 3};

  allocation_test::remaining = 0;
  const auto absentCopy = absent;
  const auto engagedCopy = engaged;
  auto assigned = engaged;

  assigned = absent;
  const bool reset = !assigned.scrollbarGlyphs;

  assigned = engaged;
  const auto *self = &assigned;

  assigned = *self;
  auto emptyAssigned = absent;
  const auto *emptySelf = &emptyAssigned;

  emptyAssigned = *emptySelf;
  const auto moved = std::move(assigned);
  allocation_test::remaining = -1;

  check(!absentCopy.scrollbarGlyphs && !emptyAssigned.scrollbarGlyphs && reset,
        "disengaged literal copies, resets and self-copies preserve absence without allocation");
  check(engagedCopy == engaged && moved == engaged && moved.scrollbarGlyphs &&
          (*moved.scrollbarGlyphs)[0][10]->text == ".",
        "engaged literal copies, assignment, self-copy and move preserve owning values without allocation");
}

void sliderPartParserAdmission() {
  const auto sheet = parsePss("Slider{slider-track-foreground:#123456;slider-fill-background:#234567;"
                              "slider-thumb-bold:false;slider-thumb-italic:true;slider-track-underline:false;}");
  check(sheet.has_value(), "PSS admits independent Slider track, fill and thumb paint leaves");
}

void thumbResolutionNoAllocation() {
  static_assert(std::is_nothrow_default_constructible_v<ComputedStyle>);
  static_assert(std::is_nothrow_copy_constructible_v<ComputedStyle>);
  static_assert(noexcept(resolveStyle(std::declval<const StyleSheet &>(), std::declval<const StyleTarget &>())));
  const auto sheet = take(parsePss("ScrollBar{scrollbar-thumb-background:#010203;scrollbar-thumb-bold:true;"
                                   "scrollbar-thumb-start-bold:false;scrollbar-thumb-single-italic:true;"
                                   "glyph-profile:nf-rounded;glyph-fallback:ascii;}"));
  const StyleTarget target{"ScrollBar", "", {}};
  const StyleSheet empty;
  allocation_test::remaining = 0;
  const ComputedStyle defaults;
  const auto defaultCopy = defaults;
  const auto absent = resolveStyle(empty, target);
  const auto resolved = resolveStyle(sheet, target);
  const auto copied = resolved;
  allocation_test::remaining = -1;
  check(!defaultCopy.scrollbarThumbSegments && !absent.scrollbarThumbSegments,
        "default and nonsegment resolution retain an absent inline segment payload without allocation");
  check(resolved.glyphs[0].profile == GlyphProfile::NF_ROUNDED && resolved.glyphs[5].fallback == GlyphFallback::ASCII,
        "logical named glyph resolution and copies remain complete without allocation");
  check(resolved.scrollbarThumbSegments && resolved == copied && !(*resolved.scrollbarThumbSegments)[0].start.bold &&
          (*resolved.scrollbarThumbSegments)[0].body.bold && (*resolved.scrollbarThumbSegments)[0].single.italic,
        "matching thumb resolution and owning copies remain noexcept and allocation-free");
}

void sliderResolutionNoAllocation() {
  static_assert(std::is_nothrow_copy_constructible_v<ComputedStyle>);
  static_assert(std::is_nothrow_copy_assignable_v<ComputedStyle>);
  const auto sheet =
    take(parsePss("*{foreground:#010203;background:#040506;bold:true;italic:true;underline:true;}"
                  "Slider{slider-track-foreground:#111213;slider-fill-background:#141516;slider-thumb-bold:false;}"
                  ".hot{slider-track-foreground:#212223;slider-thumb-italic:false;}"
                  "Slider#subject.hot:focused{slider-thumb-foreground:#313233;slider-track-underline:false;}"
                  "Slider:read-only{slider-fill-bold:false;slider-fill-underline:false;}"));
  const StyleTarget target{"Slider", "subject", {"hot"}};
  const StyleTarget ordinaryTarget{"Button", "", {}};
  const StyleSheet empty;
  allocation_test::remaining = 0;
  const auto absent = resolveStyle(empty, target);
  const auto ordinary = resolveStyle(sheet, ordinaryTarget);
  const auto resolved = resolveStyle(sheet, target);
  const auto readOnly = resolveStyle(sheet, target, {}, true);
  const auto copy = resolved;
  allocation_test::remaining = -1;
  check(!absent.sliderParts && !ordinary.sliderParts,
        "nonmatching Slider declarations retain an absent allocation-free extension");
  check(
    resolved == copy && resolved.sliderParts && (*resolved.sliderParts)[0].track.foreground == RgbColor{33, 34, 35} &&
      (*resolved.sliderParts)[0].track.background == RgbColor{4, 5, 6} &&
      (*resolved.sliderParts)[0].fill.background == RgbColor{20, 21, 22} && !(*resolved.sliderParts)[0].thumb.bold &&
      !(*resolved.sliderParts)[0].thumb.italic && (*resolved.sliderParts)[0].thumb.underline &&
      (*resolved.sliderParts)[1].thumb.foreground == RgbColor{49, 50, 51} &&
      !(*resolved.sliderParts)[1].track.underline && (*resolved.sliderParts)[2].track.underline,
    "Slider parts preserve per-leaf specificity, states, inherited paints and explicit false without allocation");
  check((*resolved.sliderParts)[0].fill.bold && (*resolved.sliderParts)[0].fill.underline &&
          !(*readOnly.sliderParts)[0].fill.bold && !(*readOnly.sliderParts)[0].fill.underline,
        "Slider read-only predicate changes only matching part leaves");
}

void sliderThemeParts() {
  for (const auto theme : {modernTheme(), nordTheme(), catppuccinLatteTheme()}) {
    const auto slider = resolveStyle(theme, {.type = "Slider"});
    const auto readOnly = resolveStyle(theme, {.type = "Slider"}, {}, true);
    const auto ordinary = resolveStyle(theme, {.type = "Button"});
    check(slider.sliderParts && !ordinary.sliderParts &&
            (*slider.sliderParts)[0].fill.foreground != (*slider.sliderParts)[0].track.foreground &&
            (*slider.sliderParts)[1].thumb.bold && !(*slider.sliderParts)[1].track.bold &&
            (*slider.sliderParts)[1].track.background == slider.normal.background &&
            (*slider.sliderParts)[1].thumb.background == slider.normal.background,
          "token themes distinguish Slider parts and focus the thumb on an unchanged surface");
    const auto &disabled = (*slider.sliderParts)[2];
    const auto &view = (*readOnly.sliderParts)[1];
    check(disabled.track.foreground == disabled.fill.foreground &&
            disabled.fill.foreground == disabled.thumb.foreground && view.track.foreground == view.fill.foreground &&
            view.fill.foreground == view.thumb.foreground && !view.thumb.bold && !view.thumb.italic &&
            !view.thumb.underline,
          "disabled and read-only Slider paints remain muted and free from decorative attributes");
  }
}

class SnapshotDefaults final : public Widget {
public:
  explicit SnapshotDefaults(ComputedStyle value = {}) : value(value) {
  }

  ComputedStyle styleDefaults() const override {
    return value;
  }

  ComputedStyle value;
};

std::shared_ptr<const StyleSnapshot> readSnapshot(Fixture &fixture, Node<Widget> node) {
  std::shared_ptr<const StyleSnapshot> result;
  take(fixture.tree->read(node, [&](const Widget &widget) {
    result = widget.computedStyle();
  }));
  return result;
}

ComputedStyle rareStyle() {
  ComputedStyle value;
  value.frame[0].line = CellStyle{.bold = false};
  value.scrollbar[0].trackPattern = ScrollbarPattern::LEGACY;
  value.scrollbarThumbSegments.emplace();
  value.sliderParts.emplace();
  (*value.sliderParts)[1].thumb.bold = true;
  value.glyphs[0].profile = GlyphProfile::DEFAULT;
  return value;
}

void sparseSnapshotValuesAndAllocation() {
  static_assert(noexcept(std::declval<const StyleSnapshot &>().flatten()));
  static_assert(noexcept(std::declval<const Widget &>().computedStyle()));
  const ComputedStyle ordinary;
  StyleSnapshot plain(ordinary);
  check(!plain.hasFrame() && !plain.hasScrollbar() && !plain.hasThumbSegments() && !plain.hasGlyphs() &&
          !plain.sliderParts(),
        "ordinary distinct styles allocate no irrelevant extension blocks");

  const auto rare = rareStyle();
  bool complete{};
  int failedAllocations{};
  for (std::ptrdiff_t budget = 0; budget < 10 && !complete; ++budget) {
    allocation_test::remaining = budget;
    try {
      const auto snapshot = std::make_shared<const StyleSnapshot>(rare);
      allocation_test::remaining = -1;
      check(snapshot->hasFrame() && snapshot->hasScrollbar() && snapshot->hasThumbSegments() && snapshot->hasGlyphs() &&
              snapshot->sliderParts(),
            "explicit empty/false/default choices retain all relevant extension blocks");
      allocation_test::remaining = 0;
      const auto flat = snapshot->flatten();
      const auto equal = *snapshot == rare;
      const auto hashesAgree = snapshot->contentHash() == StyleSnapshot::contentHash(rare);
      const auto &frame = snapshot->frame();
      const auto &scrollbar = snapshot->scrollbar();
      const auto &glyphs = snapshot->glyphs();
      const auto *thumb = snapshot->scrollbarThumbSegments();
      allocation_test::remaining = -1;
      check(flat == rare && equal && hashesAgree && frame[0].line && scrollbar[0].trackPattern && glyphs[0].profile &&
              thumb,
            "snapshot getters, equality, hash and explicit owning flatten are complete without allocation");
      complete = true;
    } catch (const std::bad_alloc &) {
      allocation_test::remaining = -1;
      ++failedAllocations;
    }
  }
  check(complete && failedAllocations == 6,
        "snapshot/control block and each sparse block, including Slider paints, have exercised failures");
}

void snapshotSharingAndRetirement() {
  std::shared_ptr<const StyleSnapshot> retained;
  std::weak_ptr<const StyleSnapshot> retired;
  {
    Fixture fixture;
    auto first = take(fixture.tree->emplace<Widget>(fixture.root));
    auto second = take(fixture.tree->emplace<Widget>(fixture.root));
    take(fixture.styles.bindBatch(
      std::array{StyleRegistration{first, {.type = "Widget"}}, StyleRegistration{second, {.type = "Widget"}}}));
    retained = readSnapshot(fixture, first);
    retired = retained;
    take(fixture.tree->read(first, [&](const Widget &widget) {
      allocation_test::remaining = 0;
      const auto owner = widget.computedStyle();
      const auto flat = owner->flatten();
      allocation_test::remaining = -1;
      check(owner == retained && flat == ComputedStyle{}, "getter ownership and owning flatten never allocate");
    }));
    check(retained == readSnapshot(fixture, second), "equal widget values share one immutable resident snapshot");
    take(fixture.styles.refresh());
    check(retained == readSnapshot(fixture, first), "equal refresh reuses a live snapshot by value");
    take(fixture.styles.replacePss("Widget{bold:true;}"));
    check(!retained->normal.bold && readSnapshot(fixture, first)->normal.bold,
          "retained owning handles preserve old values after atomic publication");
    take(fixture.tree->remove(first));
    take(fixture.tree->remove(second));
    check(!retired.expired(), "caller ownership keeps a retired snapshot alive");
  }
  check(!retained->normal.bold, "retained snapshot outlives its widget, tree and engine");
  retained.reset();
  check(retired.expired(), "no permanent interning pool retains retired presentation");
}

void sparseSnapshotTransactionFailures() {
  Fixture fixture;
  auto first = take(fixture.tree->emplace<SnapshotDefaults>(fixture.root));
  auto second = take(fixture.tree->emplace<SnapshotDefaults>(fixture.root, rareStyle()));
  take(fixture.styles.bind(first, {.type = "Widget"}));
  const auto previous = readSnapshot(fixture, first);
  const auto revision = fixture.styles.revision();
  take(fixture.tree->edit(first, [](SnapshotDefaults &widget) {
    widget.value = rareStyle();
  }));
  take(fixture.tree->consumeFrameRequest());
  const std::array registrations{StyleRegistration{first, {.type = "Widget"}},
                                 StyleRegistration{second, {.type = "Widget"}}};
  int failedAllocations{};
  bool complete{};
  for (std::ptrdiff_t budget = 0; budget < 200 && !complete; ++budget) {
    allocation_test::remaining = budget;
    auto result = fixture.styles.bindBatch(registrations);
    allocation_test::remaining = -1;
    if (result) {
      complete = true;
    } else {
      ++failedAllocations;
      check(result.error().cause == TreeError::NO_MEMORY && fixture.styles.revision() == revision &&
              readSnapshot(fixture, first) == previous && !readSnapshot(fixture, second) &&
              take(fixture.tree->consumeFrameRequest()) == Invalidation::NONE,
            "table, snapshot and rare-block allocation failures preserve old/new bindings and invalidation");
      take(fixture.tree->read(first, [&](const Widget &widget) {
        check(widget.styleRevision() == revision, "failed staging preserves each widget revision");
      }));
    }
  }
  check(complete && failedAllocations >= 7 && fixture.styles.revision() == revision + 1 &&
          readSnapshot(fixture, first) == readSnapshot(fixture, second) &&
          readSnapshot(fixture, first)->flatten() == rareStyle(),
        "mixed batch publishes one shared complete sparse snapshot after the allocation sweep");
}

void sliderPartTransactionsAndLifetime() {
  std::shared_ptr<const StyleSnapshot> retained;
  std::weak_ptr<const StyleSnapshot> retired;
  {
    Fixture fixture;
    const auto first = take(fixture.tree->emplace<SnapshotDefaults>(fixture.root));
    const auto second = take(fixture.tree->emplace<SnapshotDefaults>(fixture.root));
    take(fixture.styles.bindBatch(std::array{StyleRegistration{first, {.type = "Slider", .id = "first"}},
                                             StyleRegistration{second, {.type = "Slider", .id = "second"}}}));
    take(fixture.styles.enableLayers());
    const auto theme = take(parsePss("Slider#first{slider-thumb-foreground:#010203;slider-thumb-bold:true;}"));
    take(fixture.styles.theme(theme));
    auto application = take(parsePss("Slider{slider-thumb-foreground:#040506;slider-thumb-bold:false;}"));
    application.scope = first.id();
    take(fixture.tree->consumeFrameRequest());
    const auto layer = take(fixture.styles.addLayer(StyleTier::APPLICATION, "parts", application));
    retained = readSnapshot(fixture, first);
    retired = retained;
    check(retained->sliderParts() && (*retained->sliderParts())[0].thumb.foreground == RgbColor{4, 5, 6} &&
            !(*retained->sliderParts())[0].thumb.bold && !readSnapshot(fixture, second)->sliderParts() &&
            take(fixture.tree->consumeFrameRequest()) == Invalidation::PAINT,
          "scoped higher-tier Slider parts override specificity and publish paint-only invalidation");
    auto coreChanged = application;
    coreChanged.rules[0].declarations.bold = true;
    take(fixture.styles.replaceLayer(layer, coreChanged));
    const auto changed = readSnapshot(fixture, first);
    check(retained->normal.bold == false && changed->normal.bold && retained->sliderParts() &&
            (*retained->sliderParts())[0].track.bold == false && (*changed->sliderParts())[0].track.bold,
          "retained Slider snapshot owns complete old parts while replacement inherits the new ordinary paint");
    take(fixture.styles.removeLayer(layer));
    check((*readSnapshot(fixture, first)->sliderParts())[0].thumb.foreground == RgbColor{1, 2, 3} &&
            (*readSnapshot(fixture, first)->sliderParts())[0].thumb.bold,
          "removing Slider part layer restores the lower-tier parts");
    take(fixture.styles.theme({}));
    check(!readSnapshot(fixture, first)->sliderParts() && !readSnapshot(fixture, second)->sliderParts(),
          "clearing the last Slider part declaration restores the ordinary absent extension");
    take(fixture.tree->remove(first));
    take(fixture.tree->remove(second));
  }
  allocation_test::remaining = 0;
  const auto flat = retained->flatten();
  const detail::ComputedStyleView view(*retained);
  const auto coherent = flat == *retained && view.sliderParts == retained->sliderParts() &&
                        retained->contentHash() == StyleSnapshot::contentHash(flat);
  allocation_test::remaining = -1;
  check(coherent && (*view.sliderParts)[0].thumb.foreground == RgbColor{4, 5, 6},
        "Slider part ownership outlives engine and tree; flatten, borrowed view and hash agree without allocation");
  retained.reset();
  check(retired.expired(), "retired Slider snapshots have no permanent interning owner");
}

void independentBlockSharingAndExplicitMetadata() {
  Fixture fixture;
  auto first = take(fixture.tree->emplace<SnapshotDefaults>(fixture.root, rareStyle()));
  auto different = rareStyle();
  different.minWidth = 9;
  auto second = take(fixture.tree->emplace<SnapshotDefaults>(fixture.root, different));
  different.frame[0].line->italic = true;
  auto third = take(fixture.tree->emplace<SnapshotDefaults>(fixture.root, different));
  auto area = take(fixture.tree->emplace<ScrollArea>(fixture.root));
  take(fixture.styles.bindBatch(
    std::array{StyleRegistration{first, {.type = "Control"}}, StyleRegistration{second, {.type = "Control"}},
               StyleRegistration{third, {.type = "Control"}}, StyleRegistration{area, {.type = "Control"}}}));
  const auto theme = modernTheme();
  take(fixture.styles.replace(theme));
  const auto left = readSnapshot(fixture, first);
  const auto right = readSnapshot(fixture, second);
  const auto changed = readSnapshot(fixture, third);
  const auto scroll = readSnapshot(fixture, area);
  ComputedStyle scrollDefaults;
  take(fixture.tree->read(area, [&](const ScrollArea &widget) {
    scrollDefaults = widget.styleDefaults();
  }));
  check(left != right && left->minWidth == 0 && right->minWidth == 9 && &left->frame() == &right->frame() &&
          &left->scrollbar() == &right->scrollbar() &&
          left->scrollbarThumbSegments() == right->scrollbarThumbSegments() && &left->glyphs() == &right->glyphs(),
        "distinct ordinary core values share each equal rare block independently");
  check(&left->frame() != &changed->frame() && &left->scrollbar() == &changed->scrollbar() &&
          left->scrollbarThumbSegments() == changed->scrollbarThumbSegments() && &left->glyphs() == &changed->glyphs(),
        "one changed extension preserves independent sharing of the other families");
  check(scroll->flatten() == resolveStyle(theme, {.type = "Control"}, scrollDefaults) && scroll->frame()[1].line &&
          scroll->scrollbar()[1].thumb && scroll->frame()[1].line == scroll->scrollbar()[1].thumb,
        "real scroll controls retain focused chrome with explicit application-owned Control metadata");
  take(fixture.styles.refresh());
  check(left == readSnapshot(fixture, first) && right == readSnapshot(fixture, second),
        "live snapshots and independently shared extensions survive equal refresh without replacement");
}

void shadowStyleValues() {
  const auto sheet = take(parsePss("Label { shadow: overlay; shadow-offset-x: -2; shadow-offset-y: 1; "
                                   "shadow-color: #102030; shadow-opacity: 65; }"));
  const auto value = resolveStyle(sheet, {.type = "Label"});
  const ShadowStyle expected{ShadowMode::OVERLAY, {-2, 1}, {16, 32, 48}, 65};

  check(value.shadow && *value.shadow == expected, "PSS resolves every shadow leaf into one owning value");
  const StyleSnapshot snapshot(value);

  check(snapshot.shadow() && *snapshot.shadow() == expected && snapshot.flatten() == value,
        "sparse shadow survives snapshot publication and flattening");
  check(snapshot == value && snapshot.contentHash() == StyleSnapshot::contentHash(value),
        "shadow snapshot equality and hashing describe the same value");

  auto changed = value;
  changed.shadow->opacity = 66;

  check(!(snapshot == changed) && snapshot.contentHash() != StyleSnapshot::contentHash(changed),
        "shadow changes participate in semantic snapshot identity");
  check(!parsePss("Label:focused { shadow: overlay; }"), "shadow geometry cannot depend on paint state");
  check(!parsePss("Label { shadow-opacity: 101; }"), "PSS rejects an opacity outside its percentage range");
  check(!parsePss("Label { shadow-offset-x: 2147483648; }"), "PSS rejects an unrepresentable offset");

  const StyleSnapshot ordinary(ComputedStyle{});

  check(!ordinary.shadow() && !ordinary.hasGlyphs(), "ordinary snapshot owns no shadow extension");
}

void texturedShadowStyleValues() {
  const auto builtin = take(parsePss("Label { shadow: solid; shadow-texture: checkerboard; }"));
  const auto value = resolveStyle(builtin, {.type = "Label"});
  check(value.shadowTexture == ShadowTexture::checkerboard(), "PSS retains the named texture source");
  const StyleSnapshot snapshot(value);
  const auto paint = snapshot.texturedShadow();
  check(paint && paint->source == value.shadowTexture && paint->tile,
        "snapshot owns a prepared source and its policy-specific tile");
  check(snapshot.flatten() == value && snapshot == value && snapshot.contentHash() == StyleSnapshot::contentHash(value),
        "texture source survives flattening and semantic identity");
  const StyleSnapshot independent(value);
  check(independent == snapshot && independent.texturedShadow() != paint,
        "independently allocated textures compare by content");

  auto changed = snapshot.flatten();
  changed.shadow->offset.x = 5;
  const StyleSnapshot changedSnapshot(changed);
  check(changedSnapshot.shadow()->offset.x == 5 && changedSnapshot.texturedShadow()->appearance.offset.x == 5,
        "reconstructing a flattened style does not retain a stale prepared appearance");

  const auto custom = take(parsePss(R"(Label { shadow: solid; shadow-texture: "░ ", " ░" / ". ", " ."; })"));
  const auto customValue = resolveStyle(custom, {.type = "Label"});
  const StyleSnapshot customSnapshot(customValue);
  const auto customPaint = customSnapshot.texturedShadow();
  check(customPaint && customPaint->tile->size() == CellSize{2, 2}, "custom PSS rows prepare a rectangular tile");
  check(customPaint && !customPaint->tile->graphemeIndex(1, 0), "spaces retain transparent mask cells");
  check(!parsePss(R"(Label { shadow-texture: "..", "."; })"), "ragged resource rows are rejected");
  check(!parsePss(R"(Label { shadow-texture: "░ " / ".."; })"), "ASCII masks cannot alter Unicode holes");
  check(!parsePss("Label:focused { shadow-texture: dots; }"), "textures remain state-independent");
  check(!parsePss("Label { shadow-texture: unknown; }"), "unknown presets are rejected");
  const auto cleared = take(parsePss("Label { shadow: solid; shadow-texture: dots; } "
                                     "Label { shadow-texture: none; }"));
  const auto plain = resolveStyle(cleared, {.type = "Label"});
  check(plain.shadow && plain.shadow->mode == ShadowMode::SOLID && plain.shadowTexture.empty(),
        "clearing a texture preserves the independently selected shadow mode");
}

struct PolicyShadowCaster : Widget {
  ComputedStyle styleDefaults() const override {
    ComputedStyle value;
    value.shadow = ShadowStyle{.mode = ShadowMode::SOLID};
    value.shadowTexture = ShadowTexture::checkerboard();
    return value;
  }
};

void texturedShadowSequentialEnginePolicy() {
  auto scheduler = take(Scheduler::create());
  auto tree = take(WidgetTree::create(*scheduler));
  const auto root = take(tree->root());
  const auto first = take(tree->emplace<PolicyShadowCaster>(root));
  const auto second = take(tree->emplace<PolicyShadowCaster>(root));
  const auto snapshotOf = [&](auto node) {
    std::shared_ptr<const StyleSnapshot> result;
    take(tree->read(node, [&](const Widget &widget) {
      result = widget.computedStyle();
    }));
    return result;
  };
  {
    StyleEngine engine(*tree);
    take(engine.bind(first, {"Caster", "first", {}}));
    take(engine.bind(second, {"Caster", "second", {}}));
    take(engine.replacePss("Caster { shadow: solid; shadow-texture: checkerboard; }"));
  }
  const auto before = snapshotOf(first);
  const auto original = before->texturedShadow();
  const WidthPolicy requested{AmbiguousWidth::WIDE, EmojiWidth::TWO, 41};
  StyleEngine replacement(*tree, 4096, {}, requested);
  check(take(replacement.bind(first, {"Caster", "first", {}})) == Invalidation::PAINT,
        "changing the prepared width policy invalidates paint when logical appearance stays equal");
  take(replacement.bind(second, {"Caster", "second", {}}));
  check(take(replacement.replacePss("Caster { shadow: solid; shadow-texture: checkerboard; }")) == Invalidation::NONE,
        "same-engine replacement with the same policy retains its no-change result");
  const auto after = snapshotOf(first);
  const auto paint = after->texturedShadow();
  const auto peer = snapshotOf(second);
  const auto peerPaint = peer->texturedShadow();
  check(paint && peerPaint && paint->tile->policy() == requested && peerPaint->tile->policy() == requested,
        "both seeded bucket lookup and staged-neighbor sharing use the replacement engine policy");
  check(paint && original && paint != original && paint->source == original->source,
        "repreparation changes the physical tile without changing its logical texture source");
  check(peer == after, "equal prepared textures still share snapshots within one engine policy");
  take(replacement.replacePss("Caster { shadow: solid; shadow-texture: checkerboard; }"));
  check(snapshotOf(first) == after && snapshotOf(first)->texturedShadow() == paint,
        "same-engine repeated styling reuses the snapshot and prepared tile");

  const auto viewport = take(CellRect::from({}, {12, 6}));
  const auto body = take(CellRect::from({}, {4, 2}));
  Sink sink;
  take(tree->frame([&] {
    take(tree->arrange(root, viewport, viewport));
    take(tree->arrange(first, body, viewport));
    take(tree->paint(first, sink));
  }));
  const auto rendered = renderFullFrame(viewport.size(), sink.commands, requested);
  check(rendered.has_value(), "replacement-engine commands render under the requested complete width policy");
}

void shadowLayoutClipsAndFailure() {
  Fixture fixture;
  const auto node = take(fixture.tree->emplace<Label>(fixture.root, take(GraphemeText::from("note"))));

  take(fixture.styles.bind(node, {.type = "Label"}));
  const auto enabled = take(fixture.styles.replace(take(parsePss("Label { shadow: overlay; }"))));

  check(enabled == Invalidation::LAYOUT, "first shadow admission prepares an ancestor clip through layout");
  const auto viewport = take(CellRect::from({}, {12, 6}));
  const auto body = take(CellRect::from({-4, 0}, {3, 2}));

  take(fixture.tree->frame([&] {
    take(fixture.tree->arrange(fixture.root, viewport, viewport));
    take(fixture.tree->arrange(node, body, viewport));
    const auto geometry = take(fixture.tree->inspect(node));

    check(geometry.geometry.clip.empty() && geometry.decorationClip == viewport,
          "offscreen body retains the exact visible ancestor clip for its shadow");
    check(!geometry.parentLayoutEdge && geometry.geometry.surface == body,
          "shadow storage creates no reveal edge and never expands hit-test geometry");
    Sink sink;

    take(fixture.tree->paint(node, sink));
    check(sink.commands.size() == 1 && std::holds_alternative<ShadowCommand>(sink.commands.front()),
          "visible shadow of a fully clipped body is still emitted");
  }));

  const auto contentClip = take(CellRect::from({0, 1}, {2, 3}));
  const auto inside = take(CellRect::from({}, {3, 2}));

  take(fixture.tree->frame([&] {
    take(fixture.tree->arrange(node, inside, viewport, contentClip));
  }));
  const auto before = take(fixture.tree->inspect(node));

  check(before.decorationClip == contentClip, "explicit content clip is retained before self intersection");
  std::expected<void, TreeError> failed;

  take(fixture.tree->frame([&] {
    allocation_test::remaining = 0;
    failed = fixture.tree->arrange(node, body, viewport);
    allocation_test::remaining = -1;
  }));
  const auto after = take(fixture.tree->inspect(node));

  check(!failed && failed.error() == TreeError::NO_MEMORY, "new shadow layout reports its cold allocation failure");
  check(!after.geometry.valid && !after.geometryEpoch && !after.decorationClip && !after.parentLayoutEdge,
        "failed shadow preparation invalidates geometry, epoch and shadow clip without stale publication");
  take(fixture.tree->frame([&] {
    Sink rejected;
    const auto painted = fixture.tree->paint(node, rejected);

    check(!painted && painted.error() == TreeError::INVALID_GEOMETRY && rejected.commands.empty(),
          "failed layout never paints a retained body or an old shadow");
    take(fixture.tree->arrange(node, inside, viewport, contentClip));
  }));
  const auto recolored =
    take(fixture.styles.replace(take(parsePss("Label { shadow: overlay; shadow-color: #102030; }"))));

  check(recolored == Invalidation::PAINT, "a tint change reuses the retained ancestor clip without relayout");
}
} // namespace

int main(int argc, char **argv) {
  if (argc != 2) {
    return 2;
  }

  parserAndCascade(argv[1]);
  shadowStyleValues();
  texturedShadowStyleValues();
  texturedShadowSequentialEnginePolicy();
  shadowLayoutClipsAndFailure();
  literalStorageNoAllocation();
  sliderPartParserAdmission();
  thumbResolutionNoAllocation();
  sliderResolutionNoAllocation();
  sliderThemeParts();
  sliderPartTransactionsAndLifetime();
  sparseSnapshotValuesAndAllocation();
  snapshotSharingAndRetirement();
  sparseSnapshotTransactionFailures();
  independentBlockSharingAndExplicitMetadata();
  transactionsAndControls();
  customAtomicity();
  batchTransactions();
  batchIdentityAndOrder();
  batchBudgetAndAllocation();
  typeLineageMatchingAndValidation();
  typeLineageAdmissionAndOwnership();
  paintUsesSnapshot();
  viewsAndEditor();
  adaptedPaletteVariants();
  focusedLogRetainsTextSurface();
  focusedEditorCaretIsVisible();
  focusedTextAreaRetainsTextSurfaceAndCaret();
  ansiOutput();
  allocationRollback();

  return failures ? 1 : 0;
}
