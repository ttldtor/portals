// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "../src/widgets/dialog_detail.hpp"
#include "../src/widgets/frame_text.hpp"
#include "../src/widgets/glyph_profiles.hpp"
#include "../src/widgets/scroll_controls_state.hpp"
#include <doctest.h>
#include <portals/ui.hpp>
#include <portals/ui_file_dialog.hpp>
#include <portals/ui_style.hpp>

#include <algorithm>
#include <array>
#include <limits>
#include <source_location>
#include <type_traits>

namespace {
using namespace portals;

constexpr BorderOptions LEGACY_BORDER{PrimitiveGlyphs::ASCII, 123};
constexpr ScrollAreaOptions LEGACY_SCROLL{.frame = LEGACY_BORDER};
static_assert(LEGACY_BORDER.maxPaintCells == 123 && LEGACY_SCROLL.frame->maxPaintCells == 123);
static_assert(std::is_aggregate_v<BorderOptions> && std::is_aggregate_v<ScrollAreaOptions>);
static_assert(std::same_as<decltype(ui::button("Save").framed("rounded")), ui::Description<Button> &&>);

template <class T>
concept CanFrame = requires(T &&recipe) { std::forward<T>(recipe).framed("single"); };
static_assert(CanFrame<ui::Description<Button>> && CanFrame<ui::Description<LineEdit>>);
static_assert(!CanFrame<ui::Description<Widget>> && !CanFrame<ui::Description<Dialog>>);
static_assert(!CanFrame<ui::Description<Button> &>);

template <class T>
concept CanScrollOnFrame = requires(T &&recipe) { std::forward<T>(recipe).scrollOnFrame(); };
static_assert(CanScrollOnFrame<ui::Description<ScrollArea>>);
static_assert(!CanScrollOnFrame<ui::Description<Button>> && !CanScrollOnFrame<ui::Description<ScrollArea> &>);
static_assert(std::same_as<decltype(ui::button("Save").framed("rounded", "Actions")), ui::Description<Button> &&>);

template <class T, class E>
T take(std::expected<T, E> result, std::source_location origin = std::source_location::current()) {
  INFO("caller: " << std::string_view(origin.file_name()) << ':' << origin.line());

  if (!result) {
    if constexpr (std::same_as<E, ManagedError>) {
      ui::SceneReport report;
      report.failure = result.error();
      ui::reportToStderr(report);
    } else if constexpr (std::same_as<E, TreeError>) {
      INFO("TreeError: " << static_cast<int>(result.error()));
      REQUIRE(result);
    }
  }

  REQUIRE(result);

  if constexpr (!std::is_void_v<T>) {
    return std::move(*result);
  }
}

void layout(ManagedScene &scene, Application &app, CellSize size = {30, 12}) {
  take(scene.prepare(app, size));
  const auto viewport = take(CellRect::from({}, size));

  take(app.tree().frame([&] {
    take(layoutTree(app.tree(), app.root(), viewport, viewport));
  }));
  take(scene.completedLayout(app));
  take(app.tree().consumeFrameRequest());
}

struct Fixture {
  std::unique_ptr<Application> app;
  std::unique_ptr<ManagedScene> scene;

  explicit Fixture(ApplicationOptions options = {})
      : app(take(Application::create(options))), scene(take(ManagedScene::create(*app))) {
  }

  void arrange(CellSize size = {30, 12}) {
    layout(*scene, *app, size);
  }
};

struct FrameSink final : PaintContext {
  std::vector<std::string> text;
  std::optional<CellStyle> style;

  struct Run {
    std::string text;
    CellPoint origin;
    CellRect clip;
    CellStyle style;
  };

  std::vector<Run> runs;

  std::expected<void, TreeError> submit(std::span<const RenderCommand> commands) override {
    for (const auto &command : commands) {
      if (const auto *run = std::get_if<TextCommand>(&command)) {
        text.emplace_back(run->text.bytes());
        style = run->style;
        runs.push_back({std::string(run->text.bytes()), run->origin, run->clip, run->style});
      }
    }

    return {};
  }
};

FrameSink paint(WidgetTree &tree, Node<Widget> node) {
  FrameSink sink;

  take(tree.frame([&] {
    take(tree.paint(node, sink));
  }));

  return sink;
}

SizePolicy policy(WidgetTree &tree, Node<SizedWidget> node) {
  SizePolicy result;

  take(tree.read(node, [&](const SizedWidget &widget) {
    result = widget.sizePolicy();
  }));

  return result;
}
} // namespace

TEST_CASE("framed dimensions retain source types and route ordered size changes to the outer Border") {
  Fixture fixture;
  ui::Ref<Button> child;
  ui::Ref<Border> outer;
  auto recipe = ui::button(child, "Save", ControlStyle{}, SizePolicy{})
                  .width(7)
                  .height(3)
                  .framed(outer, "rounded")
                  .width(12)
                  .flexX(3) |
                ui::height(6);
  ui::Ref<Column> host;
  take(ui::mount(*fixture.scene, ui::vbox(std::move(recipe)).reference(host)));

  CHECK(take(fixture.app->tree().inspect(outer.node())).parent == host.node());
  CHECK(take(fixture.app->tree().inspect(child.node())).parent == outer.node());
  const auto framePolicy = policy(fixture.app->tree(), outer.node());
  const auto childPolicy = policy(fixture.app->tree(), child.node());

  CHECK(framePolicy.width.minimum == 12);
  CHECK(framePolicy.width.maximum == 12);
  CHECK(framePolicy.width.mode == SizeMode::FLEX);
  CHECK(framePolicy.width.weight == 3);
  CHECK(framePolicy.height.preferred == 6);
  CHECK(framePolicy.height.mode == SizeMode::FIXED);
  CHECK(childPolicy.width.mode != SizeMode::FIXED);
  CHECK(childPolicy.height.mode != SizeMode::FIXED);
  fixture.arrange();
  CHECK(take(outer.geometry()).local.size() == CellSize{12, 6});
  CHECK(take(child.geometry()).local.origin() == CellPoint{1, 1});
  CHECK(take(child.geometry()).local.size() == CellSize{10, 1});
}

TEST_CASE("framed content buttons keep their intrinsic width inside a larger frame") {
  Fixture fixture;
  ui::Ref<Button> child;
  ui::Ref<Border> outer;
  take(ui::mount(*fixture.scene, ui::vbox(ui::button(child, "Save").framed(outer, "single").width(12))));
  fixture.arrange();

  CHECK(policy(fixture.app->tree(), child.node()).width.mode == SizeMode::CONTENT);
  CHECK(take(child.geometry()).local.size() == CellSize{8, 1});
  CHECK(take(outer.geometry()).local.size().width == 12);
}

TEST_CASE("compact presets and pipe spelling paint the selected owning frame") {
  constexpr std::array<std::pair<std::string_view, std::string_view>, 6> PRESETS{{{"single", "\xe2\x94\x8c"},
                                                                                  {"plain", "\xe2\x94\x8c"},
                                                                                  {"rounded", "\xe2\x95\xad"},
                                                                                  {"double", "\xe2\x95\x94"},
                                                                                  {"heavy", "\xe2\x94\x8f"},
                                                                                  {"ascii", "+"}}};

  for (const auto &[name, corner] : PRESETS) {
    INFO(name);
    Fixture fixture;
    ui::Ref<Button> child;
    ui::Ref<Border> outer;

    take(ui::mount(*fixture.scene, ui::vbox(ui::button(child, "x", ControlStyle{}, SizePolicy{}) | ui::width(8) |
                                            ui::framed(outer, name) | ui::height(4))));
    fixture.arrange();
    const auto painted = paint(fixture.app->tree(), outer.node());

    CHECK(std::ranges::find(painted.text, corner) != painted.text.end());
    CHECK(take(child.geometry()).local.size() == CellSize{6, 1});
  }
}

TEST_CASE("titled compact frames match options while owning strings and retaining hit identity") {
  for (const auto pattern : {"single", "plain", "double", "heavy", "rounded", "ascii"}) {
    std::vector<std::string> expectedPaint;

    for (int spelling = 0; spelling != 3; ++spelling) {
      INFO(std::string_view(pattern) << ": " << spelling);
      Fixture fixture;
      ui::Ref<Button> child;
      ui::Ref<Border> outer;
      int clicks{};
      auto recipe = ui::button(child, "Save", ControlStyle{}, SizePolicy{})
                      .onClick([&] {
                        ++clicks;
                      })
                      .width(16);
      std::string title = "Actions";
      std::string name = pattern;

      if (spelling == 0) {
        FrameOptions options;
        options.pattern = *ui::detail::framePattern(name);
        options.title = title;
        recipe = std::move(recipe).framed(outer, std::move(options));
      } else if (spelling == 1) {
        recipe = std::move(recipe).framed(outer, name, title);
      } else {
        auto modifier = ui::framed(outer, name, title);

        name = "unknown";
        title = "changed";
        recipe = std::move(recipe) | std::move(modifier);
      }

      title = "changed again";
      take(ui::mount(*fixture.scene, ui::vbox(std::move(recipe).height(4))));
      fixture.arrange();
      const auto painted = paint(fixture.app->tree(), outer.node());

      if (spelling == 0) {
        expectedPaint = painted.text;
      } else {
        CHECK(painted.text == expectedPaint);
      }

      CHECK(std::ranges::find(painted.text, "Actions") != painted.text.end());
      CHECK(take(outer.geometry()).local.size() == CellSize{16, 4});
      CHECK(take(child.geometry()).local.size() == CellSize{14, 1});
      CHECK(take(fixture.app->tree().inspect(child.node())).parent == outer.node());
      take(fixture.app->router().invoke(child.node(), {Action::ACTIVATE}));
      CHECK(clicks == 1);
    }
  }
}

TEST_CASE("scrollOnFrame matches options without a second frame or inset") {
  for (int spelling = 0; spelling != 3; ++spelling) {
    INFO(spelling);
    Fixture fixture;
    ui::Ref<ScrollArea> area;
    ui::Ref<Button> child;
    auto recipe = ui::scrollArea(area, ui::button(child, "content").width(30).height(20));

    if (spelling == 0) {
      FrameOptions options;
      options.pattern = FramePattern::ROUNDED;
      options.title = "Sections";
      recipe = std::move(recipe).framed(std::move(options)).placement(ScrollPlacement::ON_FRAME);
    } else if (spelling == 1) {
      recipe = std::move(recipe).framed("rounded", "Sections").scrollOnFrame();
    } else {
      recipe = std::move(recipe) | ui::framed("rounded", "Sections") | ui::scrollOnFrame();
    }

    take(ui::mount(*fixture.scene, ui::vbox(std::move(recipe).width(16).height(6))));
    fixture.arrange();
    const auto layout = take(scrollAreaLayout(fixture.app->tree(), area.node()));
    const auto painted = paint(fixture.app->tree(), area.node());

    CHECK(take(area.geometry()).local.size() == CellSize{16, 6});
    CHECK(layout.placement.viewport == CellSize{14, 4});
    CHECK(layout.placement.viewportOrigin == CellPoint{1, 1});
    CHECK(layout.placement.horizontalBar);
    CHECK(layout.placement.verticalBar);
    CHECK_FALSE(layout.placement.hasCorner);
    CHECK(take(fixture.app->tree().inspect(child.node())).parent == area.node());
    CHECK(std::ranges::find(painted.text, "Sections") != painted.text.end());
  }
}

TEST_CASE("compact title and on-frame shortcuts retain typed pre-publication failures") {
  for (int failure = 0; failure != 6; ++failure) {
    INFO(failure);
    Fixture fixture;
    ui::Ref<ScrollArea> area;
    ui::Ref<Button> child;
    auto recipe = ui::scrollArea(area, ui::button(child, "content"));

    if (failure == 0) {
      recipe = std::move(recipe).framed("unknown", "Sections");
    } else if (failure == 1) {
      recipe = std::move(recipe) | ui::framed("unknown", "Sections");
    } else if (failure == 2) {
      recipe = std::move(recipe).framed("rounded", std::string_view("\xff", 1));
    } else if (failure == 3) {
      recipe = std::move(recipe) | ui::framed("rounded", std::string(FrameOptions{}.maxTitleBytes + 1, 'x'));
    } else if (failure == 4) {
      recipe = std::move(recipe).scrollOnFrame();
    } else {
      recipe = std::move(recipe) | ui::scrollOnFrame();
    }

    const auto result = ui::mount(*fixture.scene, std::move(recipe));

    REQUIRE_FALSE(result);
    CHECK(std::get<TreeError>(result.error().cause) == TreeError::INVALID_ARGUMENT);
    CHECK_FALSE(result.error().cleanup);
    CHECK(area.node() == Node<ScrollArea>{});
    CHECK(child.node() == Node<Button>{});
    CHECK(take(fixture.app->tree().inspect(fixture.scene->root())).children.empty());
  }
}

TEST_CASE("framed LineEdit retains its editable model and an optional outer observer") {
  Fixture fixture;
  const auto model = take(fixture.scene->state(std::string("draft")));
  ui::Ref<LineEdit> editor;
  ui::Ref<Border> outer;

  take(ui::mount(*fixture.scene,
                 ui::vbox(ui::lineEdit(model).reference(editor).height(4).framed(outer, "ascii").width(14))));
  fixture.arrange();
  auto changed = editor.text() = "changed";

  take(changed.result());
  CHECK(take(editor.text().get()) == "changed");
  CHECK(take(fixture.app->tree().inspect(editor.node())).parent == outer.node());
  const auto stale = outer.geometry();

  REQUIRE_FALSE(stale);
  CHECK(std::get<TreeError>(stale.error().cause) == TreeError::INVALID_GEOMETRY);
  fixture.arrange();
  const auto size = take(outer.geometry()).local.size();

  CHECK(size.width == 14);
  CHECK(size.height == 4);
}

TEST_CASE("erasure and nested Grid distinguish actual outer cells from source container children") {
  Fixture fixture;
  ui::Ref<Grid> grid, inner;
  ui::Ref<Column> column;
  ui::Ref<Button> button;
  ui::Ref<Label> value;
  ui::Ref<Border> columnFrame, gridFrame;
  auto erased = ui::detail::Access::erase(ui::vbox(ui::button(button, "left"))
                                            .reference(column)
                                            .width(8)
                                            .height(4)
                                            .framed(columnFrame, "ascii")
                                            .row(0)
                                            .column(0));
  auto nested = ui::grid(ui::label(value, "right"))
                  .columns(1)
                  .reference(inner)
                  .framed(gridFrame, "rounded")
                  .width(8)
                  .height(4)
                  .row(0)
                  .column(1);

  take(ui::mount(*fixture.scene, ui::grid(std::move(erased), std::move(nested)).columns(2).reference(grid)));
  fixture.arrange();
  const auto snapshot = take(fixture.app->tree().inspect(grid.node()));

  REQUIRE(snapshot.children.size() == 2);
  CHECK(snapshot.children[0] == columnFrame.node());
  CHECK(snapshot.children[1] == gridFrame.node());
  CHECK(take(fixture.app->tree().inspect(button.node())).parent == column.node());
  CHECK(take(fixture.app->tree().inspect(value.node())).parent == inner.node());
  take(fixture.app->tree().read(grid.node(), [&](const Grid &widget) {
    REQUIRE(widget.options().cells.size() == 2);
    CHECK(widget.options().cells[0].node == columnFrame.node().id());
    CHECK(widget.options().cells[1].node == gridFrame.node().id());
  }));
  take(fixture.app->tree().read(inner.node(), [&](const Grid &widget) {
    REQUIRE(widget.options().cells.size() == 1);
    CHECK(widget.options().cells.front().node == value.node().id());
  }));
  CHECK(take(columnFrame.geometry()).local.size() == CellSize{8, 4});
  CHECK(take(gridFrame.geometry()).local.size() == CellSize{8, 4});
  CHECK(take(inner.geometry()).local.size() == CellSize{6, 1});
}

TEST_CASE("frame validation and child setup failure roll back ancestors before publishing references") {
  Fixture fixture;
  take(ui::mount(*fixture.scene, ui::label("keep")));
  const auto before = take(fixture.app->tree().inspect(fixture.scene->root())).children;

  for (int failure = 0; failure != 3; ++failure) {
    INFO(failure);
    ui::Ref<Button> child;
    ui::Ref<Border> outer;
    int setups{};
    FrameOptions invalid;
    invalid.customGlyphs = FrameGlyphs{"xx", "+", "+", "+", "-", "|"};
    auto recipe =
      ui::button(child, "fail").setup([&](ManagedScene &, Node<Button> node) -> std::expected<void, ManagedError> {
        ++setups;

        if (failure == 2) {
          return std::unexpected(ManagedError{ManagedPhase::MOUNT, node.id(), TreeError::INVALID_ARGUMENT, {}, {}});
        }

        return {};
      });

    if (failure == 0) {
      recipe = std::move(recipe).framed(outer, "unknown");
    } else if (failure == 1) {
      recipe = std::move(recipe).framed(outer, invalid);
    } else {
      recipe = std::move(recipe).framed(outer, "ascii");
    }

    const auto result = ui::mount(*fixture.scene, std::move(recipe));

    REQUIRE_FALSE(result);
    CHECK(std::get<TreeError>(result.error().cause) == TreeError::INVALID_ARGUMENT);
    CHECK_FALSE(result.error().cleanup);
    CHECK(setups == (failure == 2 ? 1 : 0));
    CHECK(child.node() == Node<Button>{});
    CHECK(outer.node() == Node<Border>{});
    CHECK(take(fixture.app->tree().inspect(fixture.scene->root())).children == before);
  }
}

TEST_CASE("child self removal leaves its frame and explicit outer removal retires descendants") {
  Fixture fixture;
  ui::Ref<Button> child;
  ui::Ref<Border> outer;
  int clicks{};

  take(ui::mount(*fixture.scene, ui::button(child, "remove")
                                   .onClick([&] {
                                     ++clicks;
                                     take(fixture.scene->remove(child.node()));
                                   })
                                   .framed(outer, "ascii")));
  fixture.arrange();
  const auto childNode = child.node();

  take(fixture.app->router().invoke(childNode, {Action::ACTIVATE}));
  CHECK(clicks == 1);
  CHECK_FALSE(fixture.app->tree().inspect(childNode));
  CHECK(take(fixture.app->tree().inspect(outer.node())).children.empty());
  take(fixture.scene->remove(outer.node()));
  CHECK(take(fixture.app->tree().inspect(fixture.scene->root())).children.empty());

  ui::Ref<Button> second;
  ui::Ref<Border> secondOuter;
  take(ui::mount(*fixture.scene, ui::button(second, "both").framed(secondOuter)));
  const auto secondNode = second.node();
  const auto secondOuterNode = secondOuter.node();

  take(fixture.scene->remove(secondOuterNode));
  CHECK_FALSE(fixture.app->tree().inspect(secondNode));
  CHECK_FALSE(fixture.app->tree().inspect(secondOuterNode));
}

TEST_CASE("framed mount flags address outer while original child visibility remains local") {
  Fixture fixture;
  ui::Ref<Button> child;
  ui::Ref<Border> outer;

  take(ui::mount(*fixture.scene, ui::button(child, "flags").visible(false).framed(outer).enabled(false)));
  CHECK_FALSE(take(fixture.app->tree().inspect(outer.node())).visible);
  CHECK_FALSE(take(fixture.app->tree().inspect(outer.node())).enabled);
  CHECK(take(fixture.app->tree().inspect(child.node())).visible);
  take(fixture.app->tree().setVisible(outer.node(), true));
  take(fixture.app->tree().setVisible(child.node(), false));
  CHECK(take(fixture.app->tree().inspect(outer.node())).visible);
  CHECK_FALSE(take(fixture.app->tree().inspect(child.node())).visible);
}

TEST_CASE("managed framed appearance follows descendant focus theme changes and idle preparation") {
  Fixture fixture;
  ui::Ref<Button> child, other;
  ui::Ref<Border> outer;
  take(ui::mount(*fixture.scene, ui::vbox(ui::button(child, "inside")
                                            .onClick([] {
                                            })
                                            .framed(outer, "ascii")
                                            .width(12)
                                            .height(4),
                                          ui::button(other, "outside").onClick([] {
                                          }))));
  StyleSheet theme;

  for (const auto state : {StyleState::NORMAL, StyleState::FOCUSED, StyleState::DISABLED}) {
    StyleRule rule;
    rule.selector.type = "Border";
    rule.selector.state = state;
    rule.declarations.foreground = state == StyleState::NORMAL    ? RgbColor{1, 2, 3}
                                   : state == StyleState::FOCUSED ? RgbColor{4, 5, 6}
                                                                  : RgbColor{7, 8, 9};
    theme.rules.push_back(rule);
  }

  take(fixture.scene->theme(theme));
  fixture.arrange();
  take(other.focus());
  fixture.arrange();
  REQUIRE(paint(fixture.app->tree(), outer.node()).style);
  CHECK(paint(fixture.app->tree(), outer.node()).style->foreground == RgbColor{1, 2, 3});
  take(child.focus());
  fixture.arrange();
  CHECK(take(fixture.app->router().focused()) == child.node());
  CHECK(paint(fixture.app->tree(), outer.node()).style->foreground == RgbColor{4, 5, 6});
  take(fixture.scene->prepare(*fixture.app, {30, 12}));
  CHECK(take(fixture.app->tree().consumeFrameRequest()) == Invalidation::NONE);
  take(fixture.app->tree().setEnabled(outer.node(), false));
  fixture.arrange();
  CHECK(paint(fixture.app->tree(), outer.node()).style->foreground == RgbColor{7, 8, 9});
  theme.rules.back().declarations.foreground = RgbColor{9, 8, 7};
  take(fixture.scene->theme(theme));
  fixture.arrange();
  CHECK(paint(fixture.app->tree(), outer.node()).style->foreground == RgbColor{9, 8, 7});
}

TEST_CASE("resource compact frame preserves source parents and forwards its actual Grid root") {
  ui::SceneResourceOptions options;
  options.format = ui::SceneResourceFormat::CONFIGURATION;
  auto owner = ui::scene(R"(scene { Grid#grid{columns=2
    VBox#group{frame="ascii" width=12 height=6 Button#save{"Save" frame="rounded" width=10 height=4}}
    Grid#inner{columns=1 frame="double" width=8 height=4 Label#value{"value"}}
  } })",
                         options);
  const auto grid = owner.get<Grid>("grid");
  const auto group = owner.get<Column>("group");
  const auto save = owner.get<Button>("save");
  const auto inner = owner.get<Grid>("inner");
  const auto value = owner.get<Label>("value");
  take(owner.prepareChecked());
  auto &scene = take(owner.managed()).get();
  auto &app = ui::detail::SceneAccess::application(scene);
  layout(scene, app);
  const auto groupOuter = take(app.tree().inspect(group.node())).parent;
  const auto innerOuter = take(app.tree().inspect(inner.node())).parent;
  const auto saveOuter = take(app.tree().inspect(save.node())).parent;

  CHECK(take(app.tree().inspect(saveOuter)).parent == group.node());
  CHECK(take(app.tree().inspect(value.node())).parent == inner.node());
  take(app.tree().read(grid.node(), [&](const Grid &widget) {
    REQUIRE(widget.options().cells.size() == 2);
    CHECK(widget.options().cells[0].node == groupOuter.id());
    CHECK(widget.options().cells[1].node == innerOuter.id());
  }));
  CHECK(take(app.tree().inspect(saveOuter)).geometry.local.size() == CellSize{10, 4});
  CHECK(take(save.geometry()).local.size() == CellSize{8, 1});
  take(owner.close());

  Fixture fixture;
  ui::Ref<Grid> host;
  take(ui::mount(*fixture.scene,
                 ui::grid(ui::resource(R"(scene { Button{"Forwarded" frame="ascii" width=12 height=4} })", options))
                   .columns(1)
                   .reference(host)));
  fixture.arrange();
  const auto children = take(fixture.app->tree().inspect(host.node())).children;

  REQUIRE(children.size() == 1);
  CHECK(take(fixture.app->tree().inspect(children.front())).children.size() == 1);
  take(fixture.app->tree().read(host.node(), [&](const Grid &widget) {
    REQUIRE(widget.options().cells.size() == 1);
    CHECK(widget.options().cells.front().node == children.front().id());
  }));
}

TEST_CASE("title decorations share owning method pipe and native scroll frame painting") {
  constexpr std::array PRESETS{TitleDecoration::SPACED, TitleDecoration::SQUARE, TitleDecoration::ANGLE,
                               TitleDecoration::ROUND};
  constexpr std::array<std::string_view, 4> NAMES{"spaced", "square", "angle", "round"};
  constexpr std::array<std::string_view, 4> PREFIXES{" ", "[ ", "< ", "( "};
  constexpr std::array<std::string_view, 4> SUFFIXES{" ", " ]", " >", " )"};

  for (const auto pattern : {"single", "double", "heavy", "rounded", "ascii"}) {
    for (std::size_t index = 0; index < PRESETS.size(); ++index) {
      std::vector<std::string> expected;

      for (int spelling = 0; spelling < 3; ++spelling) {
        Fixture fixture;
        ui::Ref<Border> outer;
        ui::Ref<ScrollArea> scroll;
        auto recipe = ui::label("body").framed(outer, pattern, "Title").width(18).height(4);

        if (spelling == 0) {
          (void)std::move(recipe).titleDecoration(PRESETS[index]);
        } else {
          recipe = std::move(recipe) | ui::titleDecoration(NAMES[index]);
        }

        if (spelling == 2) {
          take(ui::mount(*fixture.scene, ui::vbox(ui::scrollArea(ui::label("body"))
                                                    .reference(scroll)
                                                    .framed(pattern, "Title")
                                                    .titleDecoration(NAMES[index])
                                                    .scrollOnFrame()
                                                    .width(18)
                                                    .height(4))));
        } else {
          take(ui::mount(*fixture.scene, ui::vbox(std::move(recipe))));
        }

        fixture.arrange();
        const auto painted =
          paint(fixture.app->tree(), spelling == 2 ? Node<Widget>(scroll.node()) : Node<Widget>(outer.node()));
        CHECK(std::ranges::find(painted.text, PREFIXES[index]) != painted.text.end());
        CHECK(std::ranges::find(painted.text, SUFFIXES[index]) != painted.text.end());

        if (spelling == 0) {
          expected = painted.text;
        } else {
          CHECK(painted.text == expected);
        }
      }
    }
  }
}

TEST_CASE("decorated title reserves complete ends and clips only whole title graphemes") {
  FrameOptions options;
  options.pattern = FramePattern::ASCII;
  options.title = "界e\xcc\x81Z";
  options.titleDecoration = TitleDecoration::SQUARE;

  for (std::int32_t width = 0; width <= 12; ++width) {
    Border border({}, options, {}, {}, std::in_place);
    take(border.arrange(take(CellRect::from({}, {width, 3}))));
    FrameSink sink;
    take(border.paint(sink));
    const auto title = std::ranges::find(sink.runs, options.title, &FrameSink::Run::text);

    if (width < 8) {
      CHECK(title == sink.runs.end());
      CHECK(std::ranges::find(sink.text, "[ ") == sink.text.end());
      CHECK(std::ranges::find(sink.text, " ]") == sink.text.end());
    } else {
      REQUIRE(title != sink.runs.end());
      CHECK(title->origin == CellPoint{3, 0});
      CHECK(title->clip.size().width == std::min(4, width - 6));
      const auto suffix = std::ranges::find(sink.runs, " ]", &FrameSink::Run::text);
      REQUIRE(suffix != sink.runs.end());
      CHECK(suffix->origin.x == title->origin.x + title->clip.size().width);
    }
  }

  for (const bool top : {false, true}) {
    options.sides.top = top;
    options.title = top ? "" : "hidden";
    Border border({}, options, {}, {}, std::in_place);
    take(border.arrange(take(CellRect::from({}, {12, 3}))));
    FrameSink sink;
    take(border.paint(sink));
    CHECK(std::ranges::find(sink.text, "[ ") == sink.text.end());
    CHECK(std::ranges::find(sink.text, "hidden") == sink.text.end());
  }
}

TEST_CASE("custom title ends own their sources and reject invalid byte cell and grapheme bounds") {
  FrameOptions options;
  options.title = "Title";
  options.customTitleDecoration = CustomTitleDecoration{"e\xcc\x81 ", " !"};
  Border valid({}, options, {}, {}, std::in_place);
  options.customTitleDecoration->prefix = "changed";
  take(valid.arrange(take(CellRect::from({}, {16, 3}))));
  FrameSink sink;
  take(valid.paint(sink));
  CHECK(std::ranges::find(sink.text, "e\xcc\x81 ") != sink.text.end());

  for (const auto &invalid :
       {std::string(65, 'a'), std::string(17, 'a'), std::string("界"), std::string("\n"), std::string("\xff")}) {
    Fixture fixture;
    ui::Ref<Label> child;
    ui::Ref<Border> outer;
    const auto result = ui::mount(
      *fixture.scene,
      ui::label(child, "body").framed(outer, "ascii", "Title").titleDecoration(CustomTitleDecoration{invalid, " ]"}));
    REQUIRE_FALSE(result);
    CHECK(std::get<TreeError>(result.error().cause) == TreeError::INVALID_ARGUMENT);
    CHECK(child.node() == Node<Label>{});
    CHECK(outer.node() == Node<Border>{});
    CHECK(take(fixture.app->tree().inspect(fixture.scene->root())).children.empty());
  }

  Fixture fixture;
  CHECK_FALSE(ui::mount(*fixture.scene, ui::label("body").framed("ascii", "Title").titleDecoration("unknown")));
}

TEST_CASE("frame line title and ends follow independent state cascade and theme invalidation") {
  Fixture fixture;
  ui::Ref<Button> child, other;
  ui::Ref<Border> outer;
  take(ui::mount(*fixture.scene, ui::vbox(ui::button(child, "inside")
                                            .onClick([] {
                                            })
                                            .framed(outer, "ascii", "Title")
                                            .titleDecoration("square")
                                            .width(16)
                                            .height(4),
                                          ui::button(other, "outside").onClick([] {
                                          }))));
  StyleSheet theme;

  for (const auto state : {StyleState::NORMAL, StyleState::FOCUSED, StyleState::DISABLED}) {
    StyleRule rule;
    rule.selector.type = "Border";
    rule.selector.state = state;
    rule.declarations.foreground = RgbColor{1, 2, 3};
    rule.declarations.frameLine.foreground = RgbColor{4, 5, 6};
    rule.declarations.frameTitle.foreground = RgbColor{7, 8, 9};
    rule.declarations.frameEnds.foreground = RgbColor{10, 11, 12};
    rule.declarations.frameTitle.bold = state == StyleState::FOCUSED;
    rule.declarations.frameEnds.italic = state == StyleState::DISABLED;
    theme.rules.push_back(rule);
  }

  take(fixture.scene->theme(theme));
  fixture.arrange();
  take(other.focus());

  for (int state = 0; state < 3; ++state) {
    if (state == 1)
      take(child.focus());
    if (state == 2)
      take(fixture.app->tree().setEnabled(outer.node(), false));
    fixture.arrange();
    const auto painted = paint(fixture.app->tree(), outer.node());
    const auto title = std::ranges::find(painted.runs, "Title", &FrameSink::Run::text);
    const auto ends = std::ranges::find(painted.runs, "[ ", &FrameSink::Run::text);
    REQUIRE(title != painted.runs.end());
    REQUIRE(ends != painted.runs.end());
    CHECK(painted.runs.front().style.foreground == RgbColor{4, 5, 6});
    CHECK(title->style.foreground == RgbColor{7, 8, 9});
    CHECK(title->style.bold == (state == 1));
    CHECK(ends->style.foreground == RgbColor{10, 11, 12});
    CHECK(ends->style.italic == (state == 2));
  }

  theme.rules.back().declarations.frameTitle.foreground = RgbColor{20, 21, 22};
  take(fixture.scene->theme(theme));
  fixture.arrange();
  const auto painted = paint(fixture.app->tree(), outer.node());
  const auto title = std::ranges::find(painted.runs, "Title", &FrameSink::Run::text);
  REQUIRE(title != painted.runs.end());
  CHECK(title->style.foreground == RgbColor{20, 21, 22});
  take(fixture.scene->prepare(*fixture.app, {30, 12}));
  CHECK(take(fixture.app->tree().consumeFrameRequest()) == Invalidation::NONE);
}

TEST_CASE("title ends respect top exclusions exact fitting runs and receiving width policies") {
  FrameOptions options;
  options.title = "Title";
  options.titleDecoration = TitleDecoration::SQUARE;
  const auto text = take(detail::prepareFrameText({}, options));

  for (const std::int32_t run : {4, 5}) {
    const auto bounds = take(CellRect::from({}, {12, 3}));
    const std::array exclusions{take(CellRect::from({run + 1, 0}, {4, 1}))};
    FrameSink sink;
    take(detail::paintFrame(sink, text, options, bounds, {}, exclusions));
    const auto title = std::ranges::find(sink.runs, "Title", &FrameSink::Run::text);

    if (run == 4) {
      CHECK(title == sink.runs.end());
    } else {
      REQUIRE(title != sink.runs.end());
      CHECK(title->clip.size().width == 1);
      const auto suffix = std::ranges::find(sink.runs, " ]", &FrameSink::Run::text);
      REQUIRE(suffix != sink.runs.end());
      CHECK(suffix->origin.x + 2 <= exclusions.front().origin().x);
    }
  }

  options.customTitleDecoration = CustomTitleDecoration{"·", ""};
  CHECK(detail::prepareFrameText({}, options));
  CHECK_FALSE(detail::prepareFrameText({AmbiguousWidth::WIDE}, options));
  options.customTitleDecoration.reset();
  CHECK(detail::prepareFrameText({AmbiguousWidth::WIDE}, options));
}

TEST_CASE("native scroll frame chooses the same prepared disabled title part styles") {
  Fixture fixture;
  ui::Ref<ScrollArea> scroll;
  take(ui::mount(*fixture.scene, ui::vbox(ui::scrollArea(ui::label("body"))
                                            .reference(scroll)
                                            .framed("ascii", "Title")
                                            .titleDecoration("angle")
                                            .scrollOnFrame()
                                            .width(16)
                                            .height(4)
                                            .enabled(false))));
  StyleRule rule;
  rule.selector.type = "ScrollArea";
  rule.selector.state = StyleState::DISABLED;
  rule.declarations.frameLine.foreground = RgbColor{1, 2, 3};
  rule.declarations.frameTitle.foreground = RgbColor{4, 5, 6};
  rule.declarations.frameEnds.foreground = RgbColor{7, 8, 9};
  take(fixture.scene->theme(StyleSheet{{rule}}));
  fixture.arrange();
  const auto painted = paint(fixture.app->tree(), scroll.node());
  const auto title = std::ranges::find(painted.runs, "Title", &FrameSink::Run::text);
  const auto prefix = std::ranges::find(painted.runs, "< ", &FrameSink::Run::text);
  REQUIRE(title != painted.runs.end());
  REQUIRE(prefix != painted.runs.end());
  CHECK(painted.runs.front().style.foreground == RgbColor{1, 2, 3});
  CHECK(title->style.foreground == RgbColor{4, 5, 6});
  CHECK(prefix->style.foreground == RgbColor{7, 8, 9});
}

template <class T>
concept CanSkinScrollbar = requires(T &&recipe) { std::forward<T>(recipe).scrollbar("frame"); };
static_assert(CanSkinScrollbar<ui::Description<ScrollArea>> && CanSkinScrollbar<ui::Description<ScrollBar>>);
static_assert(!CanSkinScrollbar<ui::Description<Button>> && !CanSkinScrollbar<ui::Description<ScrollArea> &>);

TEST_CASE("scrollbar compact method pipe and owning settings share geometry and part paint states") {
  for (const bool pipe : {false, true}) {
    Fixture fixture;
    ui::Ref<ScrollArea> area;
    ui::Ref<Button> outside;
    ScrollbarSkin skin{.pattern = ScrollbarPattern::ASCII, .ends = true};
    skin.corner = "@";
    auto recipe =
      ui::scrollArea(area, ui::label("body").width(40).height(30)).framed("double", "Title").width(12).height(6);
    if (pipe)
      recipe = std::move(recipe) | ui::scrollTrack("ascii") | ui::scrollThumb(ScrollbarThumbPattern::ASCII) |
               ui::scrollArrows("ascii") | ui::scrollbar(skin);
    else
      recipe = std::move(recipe)
                 .scrollbar(skin)
                 .scrollTrack(ScrollbarPattern::ASCII)
                 .scrollThumb("ascii")
                 .scrollArrows(ScrollbarArrowPattern::ASCII);
    take(ui::mount(*fixture.scene, ui::vbox(std::move(recipe), ui::button(outside, "outside").onClick([] {
    }))));
    skin.corner = "!";
    StyleSheet theme;
    for (auto state : {StyleState::NORMAL, StyleState::FOCUSED, StyleState::DISABLED}) {
      StyleRule rule;
      rule.selector.type = "ScrollArea";
      rule.selector.state = state;
      rule.declarations.scrollbarTrack.foreground = RgbColor{1, 2, 3};
      rule.declarations.scrollbarThumb.foreground = RgbColor{4, 5, 6};
      rule.declarations.scrollbarEnds.foreground = RgbColor{7, 8, 9};
      rule.declarations.scrollbarCorner.foreground = RgbColor{10, 11, 12};
      rule.declarations.scrollbarThumb.bold = state == StyleState::FOCUSED;
      rule.declarations.scrollbarEnds.italic = state == StyleState::DISABLED;
      theme.rules.push_back(rule);
    }
    take(fixture.scene->theme(theme));
    fixture.arrange();
    fixture.arrange();
    take(outside.focus());
    for (int state : {0, 1, 2}) {
      INFO("pipe=" << pipe << " state=" << state);
      if (state == 1)
        take(area.focus());
      if (state == 2)
        take(fixture.app->tree().setEnabled(area.node(), false));
      fixture.arrange();
      const auto rendered = paint(fixture.app->tree(), area.node());
      const auto find = [&](std::string_view text) {
        return std::ranges::find(rendered.runs, text, &FrameSink::Run::text);
      };
      auto track = find(".");
      auto thumb = find("#");
      auto ends = find("v");
      auto corner = find("@");
      std::string paintedGlyphs;
      for (const auto &run : rendered.runs) {
        paintedGlyphs += run.text;
      }
      INFO("painted glyphs=" << paintedGlyphs);
      REQUIRE(track != rendered.runs.end());
      REQUIRE(thumb != rendered.runs.end());
      REQUIRE(ends != rendered.runs.end());
      REQUIRE(corner != rendered.runs.end());
      CHECK(track->style.foreground == RgbColor{1, 2, 3});
      CHECK(thumb->style.foreground == RgbColor{4, 5, 6});
      CHECK(ends->style.foreground == RgbColor{7, 8, 9});
      CHECK(corner->style.foreground == RgbColor{10, 11, 12});
      CHECK(thumb->style.bold == (state == 1));
      CHECK(ends->style.italic == (state == 2));
    }
    take(fixture.scene->close());
  }
  for (const auto name : {"legacy", "frame", "minimal", "ascii"}) {
    Fixture fixture;
    take(ui::mount(*fixture.scene,
                   ui::vbox(ui::scrollArea(ui::label("body")).scrollbar(name), ui::scrollBar() | ui::scrollbar(name))));
  }
  Fixture fixture;
  CHECK_FALSE(ui::mount(*fixture.scene, ui::scrollArea(ui::label("body")).scrollbar("missing")));
  CHECK_FALSE(ui::mount(*fixture.scene, ui::scrollBar() | ui::scrollbar("missing")));
}

TEST_CASE("scrollbar preset method and pipe retain sparse context glyphs ends and byte caps") {
  for (const bool pipe : {false, true}) {
    Fixture fixture;
    ui::ControlContext controls;
    controls.defaults(
      "ScrollArea",
      {.scrollbar = {.ends = true, .maxGlyphBytes = 1, .horizontal = {.track = "H"}, .vertical = {.thumb = "Y"}}});
    ui::Ref<ScrollArea> area;
    auto recipe = ui::scrollArea(area, ui::label("body").width(40).height(30)).width(12).height(6);

    if (pipe) {
      recipe = std::move(recipe) | ui::scrollbar("ascii");
    } else {
      recipe = std::move(recipe).scrollbar("ascii");
    }

    take(ui::mount(*fixture.scene, ui::vbox(std::move(recipe)), controls));
    fixture.arrange();
    fixture.arrange();
    const auto rendered = paint(fixture.app->tree(), area.node());

    for (const auto glyph : {"H", "Y", "v"}) {
      CHECK(std::ranges::find(rendered.text, glyph) != rendered.text.end());
    }
  }
}

TEST_CASE("PSS independent patterns select prepared glyphs without replacing custom segments or frame title") {
  Fixture fixture;
  ui::Ref<ScrollArea> area;
  ScrollbarSkin skin;
  skin.vertical.thumbSingle = "o";
  skin.horizontal.track = "t";
  take(ui::mount(*fixture.scene, ui::scrollArea(area, ui::label("body").width(40).height(30))
                                   .framed("double", "Title")
                                   .titleDecoration("square")
                                   .arrows()
                                   .scrollbar(skin)
                                   .width(12)
                                   .height(6)));
  const auto document = parsePssDocument("ScrollArea{scrollbar-track-pattern:minimal;scrollbar-thumb-pattern:ascii;"
                                         "scrollbar-arrow-pattern:ascii;scrollbar-thumb-foreground:#010203;} "
                                         "ScrollArea:focused{scrollbar-track-pattern:frame;}");
  REQUIRE(document);
  take(fixture.scene->theme(document->sheet));
  fixture.arrange();
  fixture.arrange();
  const auto normal = paint(fixture.app->tree(), area.node());
  CHECK(std::ranges::find(normal.text, "o") != normal.text.end());
  CHECK(std::ranges::find(normal.text, "t") != normal.text.end());
  CHECK(std::ranges::find(normal.text, "#") != normal.text.end());
  CHECK(std::ranges::find(normal.text, "Title") != normal.text.end());
  CHECK(std::ranges::find(normal.text, "^") != normal.text.end());
  take(area.focus());
  const auto focused = paint(fixture.app->tree(), area.node());
  CHECK(std::ranges::find(focused.text, "\xe2\x95\x91") != focused.text.end());
  CHECK(std::ranges::find(focused.text, "o") != focused.text.end());
}

TEST_CASE("scrollbar appearance pipes merge behavior false values custom siblings and every part source") {
  for (const bool arrows : {false, true}) {
    INFO(arrows);
    ScrollbarSkin skin;
    skin.horizontal.track = "h";
    skin.vertical.thumbSingle = "o";
    skin.corner = "@";
    const auto verify = [&](const detail::ScrollWidgetState &state) {
      const auto options = [&](const auto &value) {
        CHECK(value.arrows == arrows);
        CHECK(value.wheelStep == 7);
        CHECK(value.keyStep == 3);
        CHECK(value.pageOverlap == 0);
        CHECK_FALSE(value.focusable);
        CHECK_FALSE(value.readOnly);
      };

      if (state.isArea) {
        options(state.area);
        CHECK(state.area.placement == ScrollPlacement::ON_FRAME);
        CHECK(state.advancedFrame);

        if (state.advancedFrame) {
          CHECK(state.advancedFrame->options.pattern == FramePattern::DOUBLE);
          CHECK(state.advancedFrame->options.title == "Title");
        }
      } else {
        options(state.bar);
      }

      CHECK(state.scrollbarSkin);

      if (!state.scrollbarSkin) {
        return;
      }

      const auto &prepared = *state.scrollbarSkin;
      const auto glyph = [&](const auto &value, std::string_view expected) {
        CHECK(value);

        if (value) {
          CHECK(value->bytes() == expected);
        }
      };
      glyph(prepared.glyphs[0], "h");
      glyph(prepared.glyphs[4], " ");
      glyph(prepared.glyphs[1], "#");
      glyph(prepared.arrows[0], "<");
      glyph(prepared.thumbSegments[7], "o");
      glyph(prepared.glyphs[8], "@");
    };
    {
      Fixture fixture;
      INFO("ScrollArea");
      ui::Ref<ScrollArea> area;
      auto recipe = ui::scrollArea(area, ui::label("body").width(40).height(30),
                                   ScrollAreaOptions{.focusable = true, .readOnly = true, .arrows = !arrows})
                      .framed("double", "Title")
                      .scrollOnFrame()
                      .arrows(arrows)
                      .wheelStep(7)
                      .keyStep(3)
                      .pageOverlap(0)
                      .focusable(false)
                      .readOnly(false)
                      .scrollbar(skin)
                      .scrollTrack("legacy") |
                    ui::scrollTrack("minimal") | ui::scrollThumb(ScrollbarThumbPattern::ASCII) |
                    ui::scrollArrows("ascii") | ui::scrollbar("frame");
      take(ui::mount(*fixture.scene, std::move(recipe).width(12).height(6)));
      take(fixture.app->tree().read(area.node(), [&](const ScrollArea &widget) {
        verify(detail::ScrollWidgetAccess::state(widget));
      }));
    }
    {
      Fixture fixture;
      INFO("ScrollBar");
      ui::Ref<ScrollBar> bar;
      auto recipe = ui::scrollBar(bar, ScrollAxis::VERTICAL,
                                  ScrollBarOptions{.focusable = true, .readOnly = true, .arrows = !arrows})
                      .arrows(arrows)
                      .wheelStep(7)
                      .keyStep(3)
                      .pageOverlap(0)
                      .focusable(false)
                      .readOnly(false)
                      .scrollbar(skin)
                      .scrollTrack("legacy") |
                    ui::scrollTrack(ScrollbarPattern::MINIMAL) | ui::scrollThumb("ascii") |
                    ui::scrollArrows(ScrollbarArrowPattern::ASCII) | ui::scrollbar("frame");
      take(ui::mount(*fixture.scene, std::move(recipe).height(10)));
      take(fixture.app->tree().read(bar.node(), [&](const ScrollBar &widget) {
        verify(detail::ScrollWidgetAccess::state(widget));
      }));
    }
  }
}

TEST_CASE("named glyph declarations share runtime typed CT and compact state resolution") {
  namespace sc = style::ct;
  constexpr auto BYTES = sc::pss(R"pss(*{glyph-profile:nf-rounded;glyph-fallback:unicode;}
    *:focused{glyph-profile:nf-chevron;} *:disabled{glyph-profile:ascii;glyph-fallback:ascii;}
    *:selected{glyph-profile:nf-slash;} *:header{glyph-profile:nf-backslash;} *:caret{glyph-profile:unicode;})pss");
  constexpr auto TYPED =
    sc::sheet(sc::parameters(),
              sc::rule(sc::selector(), sc::glyphProfile(GlyphProfile::NF_ROUNDED),
                       sc::glyphFallback(GlyphFallback::UNICODE_GLYPHS)),
              sc::rule(sc::selector(StyleState::FOCUSED), sc::glyphProfile(GlyphProfile::NF_CHEVRON)),
              sc::rule(sc::selector(StyleState::DISABLED), sc::glyphProfile(GlyphProfile::ASCII),
                       sc::glyphFallback(GlyphFallback::ASCII)),
              sc::rule(sc::selector(StyleState::SELECTED), sc::glyphProfile(GlyphProfile::NF_SLASH)),
              sc::rule(sc::selector(StyleState::HEADER), sc::glyphProfile(GlyphProfile::NF_BACKSLASH)),
              sc::rule(sc::selector(StyleState::CARET), sc::glyphProfile(GlyphProfile::UNICODE_GLYPHS)));
  constexpr auto FLAT = sc::compactSheet(
    std::array{sc::flatRule(sc::selector(), sc::glyphProfile(GlyphProfile::NF_ROUNDED),
                            sc::glyphFallback(GlyphFallback::UNICODE_GLYPHS)),
               sc::flatRule(sc::selector(StyleState::FOCUSED), sc::glyphProfile(GlyphProfile::NF_CHEVRON)),
               sc::flatRule(sc::selector(StyleState::DISABLED), sc::glyphProfile(GlyphProfile::ASCII),
                            sc::glyphFallback(GlyphFallback::ASCII)),
               sc::flatRule(sc::selector(StyleState::SELECTED), sc::glyphProfile(GlyphProfile::NF_SLASH)),
               sc::flatRule(sc::selector(StyleState::HEADER), sc::glyphProfile(GlyphProfile::NF_BACKSLASH)),
               sc::flatRule(sc::selector(StyleState::CARET), sc::glyphProfile(GlyphProfile::UNICODE_GLYPHS))});
  const auto runtime = take(parsePss(R"pss(*{glyph-profile:nf-rounded;glyph-fallback:unicode;}
    *:focused{glyph-profile:nf-chevron;} *:disabled{glyph-profile:ascii;glyph-fallback:ascii;}
    *:selected{glyph-profile:nf-slash;} *:header{glyph-profile:nf-backslash;} *:caret{glyph-profile:unicode;})pss"));
  const auto result = resolveStyle(runtime, {"ScrollBar", "", {}, true});

  CHECK(resolveStyle(sc::materialize(BYTES), {"ScrollBar", "", {}, true}) == result);
  CHECK(resolveStyle(sc::materialize(TYPED), {"ScrollBar", "", {}, true}) == result);
  CHECK(resolveStyle(sc::materialize(FLAT), {"ScrollBar", "", {}, true}) == result);
  CHECK(result.glyphs[0].profile == GlyphProfile::NF_ROUNDED);
  CHECK(result.glyphs[1].profile == GlyphProfile::NF_CHEVRON);
  CHECK(result.glyphs[2].profile == GlyphProfile::ASCII);
  CHECK(result.glyphs[3].profile == GlyphProfile::NF_SLASH);
  CHECK(result.glyphs[4].profile == GlyphProfile::NF_BACKSLASH);
  CHECK(result.glyphs[5].profile == GlyphProfile::UNICODE_GLYPHS);
  CHECK_FALSE(parsePss("*{glyph-profile:guess-font;}"));
  CHECK_FALSE(parsePss("*{glyph-fallback:nf-rounded;}"));
  CHECK_FALSE(parsePss("*{glyph-profile:'literal';}"));
  CHECK(take(style::ct::materializeDocument(FLAT)).sheet == sc::materialize(TYPED));
}

TEST_CASE("named profiles preserve frame patterns literal ends and compact method pipe parity") {
  constexpr std::array<std::string_view, 6> NAMES{"unicode",    "ascii",    "nf-rounded",
                                                  "nf-chevron", "nf-slash", "nf-backslash"};
  constexpr std::array PROFILES{GlyphProfile::UNICODE_GLYPHS, GlyphProfile::ASCII,    GlyphProfile::NF_ROUNDED,
                                GlyphProfile::NF_CHEVRON,     GlyphProfile::NF_SLASH, GlyphProfile::NF_BACKSLASH};

  for (std::size_t index = 0; index < NAMES.size(); ++index) {
    std::vector<std::string> methodText;

    for (bool pipe : {false, true}) {
      Fixture fixture;
      ui::Ref<Border> outer;
      auto recipe = ui::label("body").framed(outer, "double", "Title").titleDecoration("profile").width(20).height(4);

      if (pipe) {
        recipe = std::move(recipe) | ui::glyphProfile(NAMES[index]) | ui::glyphFallback("unicode");
      } else {
        (void)std::move(recipe).glyphProfile(PROFILES[index]).glyphFallback(GlyphFallback::UNICODE_GLYPHS);
      }

      take(ui::mount(*fixture.scene, std::move(recipe)));
      fixture.arrange();
      const auto painted = paint(fixture.app->tree(), outer.node());
      const auto ends = take(detail::profileTitleEnds({PROFILES[index]}, {}));

      CHECK(std::ranges::find(painted.text, ends.prefix) != painted.text.end());
      CHECK(std::ranges::find(painted.text, ends.suffix) != painted.text.end());
      CHECK(std::ranges::find(painted.text, index == 1 ? "+" : "╔") != painted.text.end());

      if (pipe) {
        CHECK(painted.text == methodText);
      } else {
        methodText = painted.text;
      }
    }
  }

  FrameOptions options;
  options.border.glyphSelection = {GlyphProfile::NF_ROUNDED};
  options.title = "Title";
  options.titleDecoration = TitleDecoration::SQUARE;
  CHECK(take(detail::prepareFrameText({}, options)).prefix.bytes() == "[ ");
  options.titleDecoration = TitleDecoration::NONE;
  CHECK(take(detail::prepareFrameText({}, options)).prefix.bytes().empty());
  options.titleDecoration = TitleDecoration::PROFILE;
  options.customTitleDecoration = CustomTitleDecoration{"A", "Z"};
  CHECK(take(detail::prepareFrameText({}, options)).prefix.bytes() == "A");
  options.customGlyphs = FrameGlyphs{"1", "2", "3", "4", "-", "!"};
  options.border.glyphSelection.profile = GlyphProfile::ASCII;
  CHECK(take(detail::prepareFrameText({}, options)).glyphs[0].bytes() == "1");
}

TEST_CASE("loaded profiles retain manual maps beneath PSS and strict enum admission") {
  ui::SceneResourceOptions options;
  options.format = ui::SceneResourceFormat::CONFIGURATION;
  auto scene = ui::scene(
    R"(scene { ScrollBar#bar{axis=HORIZONTAL glyphProfile=NF_ROUNDED glyphFallback=ASCII width=16} })", options);
  const auto bar = scene.get<ScrollBar>("bar");

  scene | ui::style("ScrollBar{glyph-profile:nf-slash;glyph-fallback:unicode;}");
  take(scene.prepareChecked());
  scene.configure([&](ManagedScene &, Application &app) {
    take(app.tree().read(bar.node(), [&](const ScrollBar &widget) {
      const auto &state = detail::ScrollWidgetAccess::state(widget);
      CHECK(state.glyphSelection.profile == GlyphProfile::NF_ROUNDED);
      CHECK(state.glyphSelection.fallback == GlyphFallback::ASCII);
      REQUIRE(state.glyphProfiles);
      CHECK(state.glyphProfiles->states[0]->scrollSelection.profile == GlyphProfile::NF_SLASH);
      CHECK(state.glyphProfiles->states[0]->scrollSelection.fallback == GlyphFallback::UNICODE_GLYPHS);
    }));
  });
  take(scene.checked());
  auto invalid = ui::scene(ui::scrollBar().glyphProfile("guess-font"));
  CHECK_FALSE(invalid.prepareChecked());
}

namespace {
struct HiddenDialogExecutor final : BackgroundExecutor {
  std::size_t submissions{};

  std::expected<BackgroundTicket, BackgroundError> submit(std::unique_ptr<BackgroundJob> &) override {
    ++submissions;

    return std::unexpected(BackgroundError::WOULD_BLOCK);
  }

  void service() noexcept override {
  }

  std::uint64_t capacityEpoch() const noexcept override {
    return 1;
  }
};

struct DialogCommandSink final : PaintContext {
  std::vector<RenderCommand> commands;

  std::expected<void, TreeError> submit(std::span<const RenderCommand> batch) override {
    for (const auto &command : batch) {
      commands.emplace_back(command);
    }

    return {};
  }
};

std::size_t headingLabels(WidgetTree &tree, Node<Widget> node, std::string_view title) {
  std::size_t count{};

  take(tree.read(node, [&](const Widget &widget) {
    if (const auto *label = dynamic_cast<const Label *>(&widget); label && label->text().bytes() == title) {
      ++count;
    }
  }));

  for (const auto child : take(tree.inspect(node)).children) {
    count += headingLabels(tree, child, title);
  }

  return count;
}

std::string dialogTopRow(Fixture &fixture, Node<Widget> panel) {
  std::string row;

  take(fixture.app->tree().frame([&] {
    DialogCommandSink sink;

    take(fixture.app->tree().paint(panel, sink));

    const auto size = take(fixture.app->tree().inspect(panel)).geometry.local.size();
    const auto frame = take(renderFullFrame(size, sink.commands));

    for (std::int32_t column = 0; column < size.width; ++column) {
      const auto cell = take(frame.at({column, 0}));

      if (cell.cell.kind != CellKind::CONTINUATION) {
        row += cell.glyph;
      }
    }
  }));

  return row;
}

ui::ControlSettings dialogFramePolicy() {
  ui::ControlSettings policy;

  policy.dialog.titlePlacement = DialogTitlePlacement::FRAME;
  policy.dialog.frame.pattern = FramePattern::ROUNDED;
  policy.dialog.frame.titleDecoration = TitleDecoration::SQUARE;
  policy.dialog.frame.titleAlignment = FrameTitleAlignment::START;
  policy.dialog.frame.maxTitleBytes = 128;

  return policy;
}

struct DialogBodyProbe : SizedWidget {
  explicit DialogBodyProbe(int *constructions) {
    ++*constructions;
  }
};
} // namespace

TEST_CASE("native dialog FRAME owns its title and removes only the legacy heading row") {
  static_assert(std::same_as<decltype(DialogOptions{}.frame), BorderOptions>);
  constexpr DialogOptions LEGACY{DialogMode::MODAL, DialogPlacement::CENTER, {60, 20}, 1, 1, true, {}, {false}};
  static_assert(LEGACY.titlePlacement == DialogTitlePlacement::HEADING);

  for (const bool edge : {false, true}) {
    Fixture fixture;
    ui::Ref<Dialog> dialog;
    ui::Ref<Label> body;
    DialogOptions options;

    if (edge) {
      options.titlePlacement = DialogTitlePlacement::FRAME;
      options.framePattern = FramePattern::ROUNDED;
      options.titleDecoration = TitleDecoration::SQUARE;
    }

    std::string title = "Owned title";
    auto layer = ui::dialog(dialog, std::string_view(title), ui::label(body, "Body").width(20).height(1), options);

    title = "Changed after recipe construction";
    take(ui::mount(*fixture.scene, ui::overlayHost(ui::label("Backdrop"), std::move(layer))));
    take(dialog.open().result());
    fixture.arrange();

    const auto panel = take(fixture.app->tree().inspect(dialog.node())).children.front();
    const auto outer = take(fixture.app->tree().inspect(panel)).geometry.surface;
    const auto inner = take(fixture.app->tree().inspect(body.node())).geometry.surface;

    CHECK(inner.origin().y - outer.origin().y == (edge ? 1 : 2));
    CHECK(outer.size().height == (edge ? 3 : 4));
    CHECK(headingLabels(fixture.app->tree(), dialog.node(), "Owned title") == (edge ? 0u : 1u));

    const auto top = dialogTopRow(fixture, panel);

    CHECK(top.starts_with(edge ? "╭─[ Owned title ]─" : "┌─"));
    take(dialog.dismiss().result());
  }
}

TEST_CASE("native frame captions reserve actual Close cells and retain whole Unicode clipping") {
  for (const auto placement : {DialogClosePlacement::START, DialogClosePlacement::END}) {
    for (const auto alignment : {FrameTitleAlignment::START, FrameTitleAlignment::CENTER, FrameTitleAlignment::END}) {
      for (const auto width : {2, 4, 5, 9, 18, 40}) {
        FrameOptions options;

        options.pattern = FramePattern::ROUNDED;
        options.title = "Á中 title with a long clipped tail";
        options.titleDecoration = TitleDecoration::SQUARE;
        options.titleAlignment = alignment;

        detail::DialogPanel panel({}, options, {.enabled = true, .placement = placement});
        DialogCommandSink sink;

        take(panel.arrange(take(CellRect::from({}, {width, 5}))));
        take(panel.paint(sink));
        take(renderFullFrame({width, 5}, sink.commands));

        const auto closeX = placement == DialogClosePlacement::START ? 1 : width - 4;
        const auto close = take(CellRect::from({closeX, 0}, {3, 1}));

        for (const auto &command : sink.commands) {
          if (const auto *run = std::get_if<TextCommand>(&command); run && run->text.bytes() == options.title) {
            CHECK(run->origin.y == 0);
            CHECK(run->clip.origin().x >= 2);
            CHECK(run->clip.right() <= width - 2);

            if (width >= detail::DIALOG_CLOSE_MIN_PANEL_WIDTH) {
              CHECK(run->clip.intersection(close).empty());
            }
          }
        }
      }
    }
  }

  FrameOptions options;

  options.pattern = FramePattern::ROUNDED;
  options.title = "Title";
  options.titleDecoration = TitleDecoration::SQUARE;

  WidthPolicy wide;

  wide.ambiguous = AmbiguousWidth::WIDE;
  wide.revision = 42;

  detail::DialogPanel fallback(wide, options, {.enabled = false});
  DialogCommandSink output;

  take(fallback.arrange(take(CellRect::from({}, {18, 3}))));
  take(fallback.paint(output));
  CHECK(take(renderFullFrame({18, 3}, output.commands, wide)).at({0, 0})->glyph == "+");

  options.border.maxPaintCells = 8;

  detail::DialogPanel capped({}, options, {.enabled = false});
  DialogCommandSink denied;

  take(capped.arrange(take(CellRect::from({}, {3, 3}))));
  const auto failure = capped.paint(denied);

  CHECK_FALSE(failure);
  CHECK(failure.error() == TreeError::WOULD_BLOCK);
  CHECK(denied.commands.empty());
}

TEST_CASE("shared Dialog and ThemeSelector policies reach native file and appearance panels") {
  HiddenDialogExecutor executor;
  Fixture fixture({.backgroundExecutor = &executor});
  ui::ControlContext controls;
  const auto policy = dialogFramePolicy();

  controls.defaults("Dialog", policy);
  controls.defaults("ThemeSelector", policy);

  ui::Ref<Dialog> ordinary, fileView, themeView;
  ui::FileDialog file;
  ui::Ref<ThemeSelector> selector;
  int previews{};

  take(
    ui::mount(*fixture.scene,
              ui::overlayHost(ui::label("Backdrop"), ui::dialog(ordinary, "Ordinary", ui::label("Body")),
                              ui::fileDialog(file, {.initialDirectory = "."},
                                             [](FileDialogResult) {
                                             })
                                .reference(fileView)
                                .settings({.title = TextValue{"Open book"}}),
                              ui::themeSelector(selector, ui::ThemeSelectorCatalog{.choices = {{"base", "Base",
                                                                                                [&] {
                                                                                                  ++previews;
                                                                                                  return StyleSheet{};
                                                                                                }}}})
                                .reference(themeView)),
              controls));

  for (const auto node : {ordinary.node(), fileView.node(), themeView.node()}) {
    take(fixture.app->tree().read(node, [&](const Dialog &value) {
      const auto actual = value.options();

      CHECK(actual.titlePlacement == DialogTitlePlacement::FRAME);
      CHECK(actual.framePattern == FramePattern::ROUNDED);
      CHECK(actual.titleDecoration == TitleDecoration::SQUARE);
      CHECK(actual.titleAlignment == FrameTitleAlignment::START);
      CHECK(actual.maxTitleBytes == 128);
    }));
  }

  CHECK(headingLabels(fixture.app->tree(), fileView.node(), "Open book") == 0);
  CHECK(previews == 0);
  CHECK(executor.submissions == 0);
  CHECK_FALSE(file.opened());
  take(fixture.app->tree().read(themeView.node(), [&](const Dialog &value) {
    CHECK(value.options().mode == DialogMode::MODAL);
    CHECK_FALSE(value.options().closeOnEscape);
  }));
}

TEST_CASE("resource FRAME captions resolve once before body construction and retain typed byte bounds") {
  for (const auto maximum : {2, 64}) {
    ui::Ref<Dialog> view;
    ui::SceneResourceOptions resource;
    int resolutions{}, bodies{};

    resource.format = ui::SceneResourceFormat::CONFIGURATION;
    resource.resolver = [&](std::string_view key) -> std::expected<std::string, TextResourceError> {
      CHECK(key == "caption");
      ++resolutions;
      return "Resolved title";
    };
    take(resource.registry.add<DialogBodyProbe>("Probe", [&](ui::SceneResourceArguments) {
      return ui::custom<DialogBodyProbe>(&bodies);
    }));

    const auto source = "scene{OverlayHost{Label{} Dialog#frame{title=i18n(\"caption\") "
                        "dialog{titlePlacement=FRAME frame{pattern=ROUNDED "
                        "titleDecoration=SQUARE titleAlignment=START maxTitleBytes=" +
                        std::to_string(maximum) + "}} Probe{}}}}";
    auto owner = ui::scene(source, resource);

    view = owner.get<Dialog>("frame");

    const auto prepared = owner.prepareChecked();

    CHECK(resolutions == 1);
    CHECK(static_cast<bool>(prepared) == (maximum == 64));
    CHECK(bodies == (maximum == 64 ? 1 : 0));
    CHECK((view.node() != Node<Dialog>{}) == (maximum == 64));

    if (maximum == 2) {
      REQUIRE_FALSE(prepared);
      REQUIRE(prepared.error().text);
      CHECK(prepared.error().text->kind == TextErrorKind::INPUT_LIMIT);
    } else {
      take(prepared);
    }
    take(owner.close());
  }
}

TEST_CASE("legacy HEADING caption limits remain independent of FRAME limits") {
  DialogOptions unused;

  unused.maxTitleBytes = 0;
  CHECK(Dialog::validate(unused));
  unused.titlePlacement = DialogTitlePlacement::FRAME;
  CHECK_FALSE(Dialog::validate(unused));

  for (const auto placement : {DialogTitlePlacement::HEADING, DialogTitlePlacement::FRAME}) {
    Fixture fixture;
    ui::Ref<Dialog> view;
    DialogOptions options;

    options.titlePlacement = placement;

    const auto result =
      ui::mount(*fixture.scene, ui::overlayHost(ui::label("Backdrop"),
                                                ui::dialog(view, std::string(5000, 'x'), ui::label("Body"), options)));

    CHECK(static_cast<bool>(result) == (placement == DialogTitlePlacement::HEADING));
    CHECK((view.node() != Node<Dialog>{}) == (placement == DialogTitlePlacement::HEADING));
  }
}

TEST_CASE("progress snapshots reject invalid inputs and use bounded deterministic phases") {
  using namespace std::chrono_literals;
  ProgressState state{ProgressMode::DETERMINATE, .3};

  CHECK(state.valid());
  CHECK(progressCellActive(state, 2, 10));
  CHECK_FALSE(progressCellActive(state, 3, 10));
  CHECK(progressPhase(1250ms, 1s) == .25);
  const auto longest = std::chrono::nanoseconds{std::numeric_limits<std::int64_t>::max()};

  REQUIRE(progressPhase(longest - 1ns, longest));
  CHECK(*progressPhase(longest - 1ns, longest) < 1.);
  CHECK(*progressPhase(longest - 1ns, longest) > .99);
  CHECK_FALSE(progressPhase(-1ns, 1s));
  CHECK_FALSE(progressPhase(1s, 0ns));
  CHECK_FALSE(progressCellActive(state, 0, 0));
  CHECK_FALSE(progressCellActive(state, 0, std::numeric_limits<std::uint64_t>::max()));

  for (const auto invalid :
       {-1., 1.01, std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN()}) {
    state.value = invalid;
    CHECK_FALSE(state.valid());
    CHECK_FALSE(progressCellActive(state, 0, 10));
  }

  state = {ProgressMode::INDETERMINATE, 0, .9, .2};
  CHECK(progressCellActive(state, 9, 10));
  CHECK(progressCellActive(state, 0, 10));
  CHECK_FALSE(progressCellActive(state, 1, 10));
  state.phase = 1;
  CHECK(progressCellActive(state, 0, 10));
  state.segment = 0;
  CHECK_FALSE(state.valid());
}

TEST_CASE("frame progress follows the clockwise path without replacing rounded corners") {
  Fixture fixture;
  ui::Ref<Border> frame;
  FrameOptions options;

  options.pattern = FramePattern::ROUNDED;
  options.progress = {ProgressMode::DETERMINATE, .5};
  options.progressStyle = CellStyle{RgbColor{12, 144, 166}, {}, true};
  take(ui::mount(*fixture.scene, ui::label("content").framed(frame, options).width(8).height(5)));
  fixture.arrange({8, 5});

  const auto filled = paint(fixture.app->tree(), frame.node());

  REQUIRE(filled.runs.size() == 22);
  for (const auto &run : filled.runs) {
    const auto point = run.origin;
    const bool active = point.y == 0 || (point.x == 7 && point.y <= 3);

    CHECK((run.style == *options.progressStyle) == active);
  }
  CHECK(filled.runs.front().text == "╭");
  take(setBorderProgress(fixture.app->tree(), frame.node(), {}));
  const auto ordinary = paint(fixture.app->tree(), frame.node());

  REQUIRE(ordinary.runs.size() == filled.runs.size());
  for (std::size_t i = 0; i != ordinary.runs.size(); ++i) {
    CHECK(ordinary.runs[i].text == filled.runs[i].text);
    CHECK(ordinary.runs[i].origin == filled.runs[i].origin);
  }
}

TEST_CASE("frame progress preserves the title, content geometry and checked mutation boundary") {
  Fixture fixture;
  ui::Ref<Border> frame;
  ui::Ref<Button> button;
  FrameOptions options;

  options.title = "Work";
  options.titleDecoration = TitleDecoration::SQUARE;
  options.pattern = FramePattern::ROUNDED;
  take(ui::mount(*fixture.scene, ui::button(button, "Pause").framed(frame, options).width(24).height(6)));
  fixture.arrange({24, 6});

  const auto geometry = take(button.geometry());
  const auto original = paint(fixture.app->tree(), frame.node());

  take(setBorderProgress(fixture.app->tree(), frame.node(), {ProgressMode::SUCCEEDED}));
  const auto completed = paint(fixture.app->tree(), frame.node());

  REQUIRE(completed.runs.size() == original.runs.size());
  for (std::size_t i = 0; i != completed.runs.size(); ++i) {
    CHECK(completed.runs[i].text == original.runs[i].text);
    CHECK(completed.runs[i].origin == original.runs[i].origin);
  }
  CHECK(take(button.geometry()).local == geometry.local);
  take(fixture.app->tree().consumeFrameRequest());
  take(setBorderProgress(fixture.app->tree(), frame.node(), {ProgressMode::SUCCEEDED}));
  CHECK_FALSE(take(fixture.app->tree().consumeFrameRequest()));

  auto invalid = ProgressState{ProgressMode::DETERMINATE, -1};
  CHECK(setBorderProgress(fixture.app->tree(), frame.node(), invalid) == std::unexpected(TreeError::INVALID_ARGUMENT));
  CHECK_FALSE(take(fixture.app->tree().consumeFrameRequest()));

  take(fixture.app->tree().frame([&] {
    CHECK_FALSE(setBorderProgress(fixture.app->tree(), frame.node(), {}));
  }));
}

TEST_CASE("progress paths collapse correctly for narrow and degenerate frame allocations") {
  for (const auto size : {CellSize{1, 1}, CellSize{1, 5}, CellSize{5, 1}, CellSize{2, 2}, CellSize{32, 12}}) {
    Fixture fixture;
    ui::Ref<Border> frame;
    FrameOptions options;

    options.progress = {ProgressMode::SUCCEEDED};
    options.progressStyle = CellStyle{RgbColor{3, 100, 160}, {}, true};
    take(ui::mount(*fixture.scene, ui::label("").framed(frame, options).width(size.width).height(size.height)));
    fixture.arrange(size);
    const auto sink = paint(fixture.app->tree(), frame.node());

    for (const auto &run : sink.runs) {
      CHECK(run.style == *options.progressStyle);
      CHECK(run.origin.x >= 0);
      CHECK(run.origin.x < size.width);
      CHECK(run.origin.y >= 0);
      CHECK(run.origin.y < size.height);
    }
  }
}

TEST_CASE("terminal progress states preserve completed work and existing paint caps") {
  for (const auto mode : {ProgressMode::FAILED, ProgressMode::CANCELLED}) {
    CHECK(progressCellActive({mode, .5}, 4, 10));
    CHECK_FALSE(progressCellActive({mode, .5}, 5, 10));
  }

  Fixture fixture;
  ui::Ref<Border> frame;
  FrameOptions options;

  options.border.maxPaintCells = 4;
  options.progress = {ProgressMode::SUCCEEDED};
  take(ui::mount(*fixture.scene, ui::label("").framed(frame, options).width(8).height(4)));
  fixture.arrange({8, 4});
  FrameSink sink;

  take(fixture.app->tree().frame([&] {
    CHECK(fixture.app->tree().paint(frame.node(), sink) == std::unexpected(TreeError::WOULD_BLOCK));
  }));
  CHECK(sink.runs.empty());
  options.progress.mode = static_cast<ProgressMode>(99);
  CHECK_FALSE(Border::validateFrame(options));
}

TEST_CASE("progress color overrides preserve the resolved frame background") {
  Fixture fixture;
  ui::Ref<Border> frame;
  FrameOptions options;
  options.progress = {ProgressMode::SUCCEEDED};
  options.progressStyle = CellStyle{RgbColor{10, 140, 180}, {}, true};
  take(ui::mount(*fixture.scene, ui::label("").framed(frame, options).width(8).height(4)));
  take(fixture.scene->theme(take(parsePss("Border { background: #1e2832; foreground: #bec3cd; }"))));
  fixture.arrange({8, 4});
  const auto sink = paint(fixture.app->tree(), frame.node());

  REQUIRE_FALSE(sink.runs.empty());
  for (const auto &run : sink.runs) {
    CHECK(run.style.foreground == options.progressStyle->foreground);
    CHECK(run.style.background == RgbColor{30, 40, 50});
  }
}
