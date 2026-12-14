// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>

#include "../src/widgets/menu_bar_state.hpp"
#include "support/managed_text_fixture.hpp"
#include <portals/ui_menu_bar.hpp>

namespace {
struct MenuBarFixture : Fixture {
  ui::Ref<MenuBar> bar;
  ui::Ref<Button> opener;

  void mount(std::initializer_list<PopupEntry> entries, MenuBarOptions options = {}, CellSize size = {60, 16}) {
    take(ui::mount(*scene, ui::vbox(ui::menuBar(bar, entries, options), ui::button(opener, "Body").onClick([] {
    }))));
    layout(size);
    take(scene->focus(opener.node()));
  }

  void layout(CellSize size = {60, 16}) {
    for (int pass = 0; pass < 2; ++pass) {
      std::optional<LayoutSnapshot> snapshot;
      take(scene->prepare(*app, size));
      take(app->tree().frame([&] {
        const auto bounds = take(CellRect::from({}, size));
        take(layoutTree(app->tree(), take(app->tree().root()), bounds, bounds));
        snapshot = take(LayoutSnapshot::capture(app->tree(), scene->root(), LayoutSnapshotProfile::GEOMETRY));
      }));
      take(scene->prepareViews(*app, *snapshot));
      take(scene->completedLayout(*app));
    }
  }

  void send(InputEvent event) {
    if (!take(scene->input(*app, event))) {
      take(app->router().dispatch(event));
    }
  }

  void key(InputKey value, char32_t scalar = 0, KeyAction phase = KeyAction::PRESS, InputModifiers modifiers = {}) {
    send(KeyEvent{value, scalar, modifiers, phase});
  }

  void pointer(std::int32_t column, MouseAction action = MouseAction::PRESS, MouseButton button = MouseButton::LEFT) {
    MouseInputEvent event;
    event.column = column;
    event.row = take(scene->geometry(bar.node())).surface.origin().y;
    event.button = button;
    event.action = action;
    send(event);
  }

  Node<PopupMenu> popup() {
    return take(ui::detail::MenuBarAccess::record(*scene, bar.node()))->popup;
  }

  std::size_t panels() {
    std::size_t result{};
    take(app->tree().read(popup(), [&](const PopupMenu &menu) {
      result = menu.panelCount();
    }));

    return result;
  }

  std::optional<std::size_t> selected() {
    std::optional<std::size_t> result;
    take(app->tree().read(bar.node(), [&](const MenuBar &menu) {
      result = menu.selectedIndex();
    }));

    return result;
  }

  std::vector<CellRect> paintedPanels(bool includeOneCell = false) {
    struct Capture : PaintContext {
      bool includeOneCell{};
      std::vector<CellRect> panels = std::vector<CellRect>(0);

      std::expected<void, TreeError> submit(std::span<const RenderCommand> commands) override {
        for (const auto &command : commands) {
          if (const auto *fill = std::get_if<FillCommand>(&command);
              fill && (fill->area.size().height > 1 || includeOneCell)) {
            panels.push_back(fill->area);
          }
        }

        return {};
      }
    } capture;

    capture.includeOneCell = includeOneCell;

    take(app->tree().frame([&] {
      take(app->tree().paint(popup(), capture));
    }));
    const auto origin = take(scene->geometry(popup())).surface.origin();

    for (auto &panel : capture.panels) {
      panel = take(panel.translated(origin));
    }

    return capture.panels;
  }

  void clickPanel(const CellRect &panel) {
    MouseInputEvent event;
    event.column = panel.origin().x + 1;
    event.row = panel.origin().y + 1;
    event.button = MouseButton::LEFT;
    event.action = MouseAction::PRESS;
    send(event);
  }
};
} // namespace

TEST_CASE("menu bar activation is explicit and restores the entry focus before invoking a shared action") {
  MenuBarFixture fixture;
  ui::ActionSet actions;
  int calls{};
  auto save = actions.action("save", "Save", [&] {
    CHECK_FALSE(take(fixture.bar.opened()));
    CHECK_FALSE(take(fixture.bar.activated()));
    CHECK(take(fixture.app->router().focused()) == fixture.opener.node());
    ++calls;
  });
  fixture.mount({ui::submenu("File", {ui::menuItem(save, U's')}, U'f')});
  CHECK_FALSE(take(fixture.bar.activated()));
  take(fixture.bar.activate().result());
  CHECK(take(fixture.bar.activated()));
  CHECK_FALSE(take(fixture.bar.opened()));
  fixture.key(InputKey::DOWN);
  fixture.layout();
  CHECK(take(fixture.bar.opened()));
  take(fixture.bar.activate().result());
  CHECK(take(fixture.bar.opened()));
  fixture.key(InputKey::CHARACTER, U's');
  CHECK(calls == 1);
}

TEST_CASE("menu bar pointer captures body focus before router focus and switches within one popup") {
  MenuBarFixture fixture;
  ui::ActionSet actions;
  auto leaf = actions.action("leaf", "Leaf", [] {
  });
  fixture.mount({ui::submenu("File", {ui::menuItem(leaf)}), ui::submenu("Edit", {ui::menuItem(leaf)})});
  const auto popup = fixture.popup();
  fixture.pointer(1);
  fixture.layout();
  CHECK(take(fixture.bar.opened()));
  CHECK(fixture.selected() == 0);
  fixture.pointer(7);
  fixture.layout();
  CHECK(fixture.selected() == 1);
  CHECK(fixture.popup() == popup);
  fixture.key(InputKey::ESCAPE);
  CHECK(take(fixture.app->router().focused()) == fixture.opener.node());
  CHECK_FALSE(take(fixture.bar.activated()));
}

TEST_CASE("menu bar root arrows switch headers while nested arrows and Escape keep popup semantics") {
  MenuBarFixture fixture;
  ui::ActionSet actions;
  auto leaf = actions.action("leaf", "Leaf", [] {
  });
  fixture.mount(
    {ui::submenu("File", {ui::submenu("Nested", {ui::menuItem(leaf)})}), ui::submenu("Edit", {ui::menuItem(leaf)})});
  take(fixture.bar.open(0).result());
  fixture.key(InputKey::RIGHT);
  CHECK(fixture.panels() == 2);
  fixture.key(InputKey::ESCAPE, 0, KeyAction::REPEAT);
  CHECK(fixture.panels() == 2);
  fixture.key(InputKey::ESCAPE);
  CHECK(fixture.panels() == 1);
  fixture.key(InputKey::LEFT);
  CHECK(fixture.selected() == 1);
  CHECK(take(fixture.bar.opened()));
  fixture.key(InputKey::RIGHT);
  CHECK(fixture.selected() == 0);
}

TEST_CASE("menu bar overflow exposes every group through keyboard and pointer at one-cell width") {
  MenuBarFixture fixture;
  ui::ActionSet actions;
  int first{}, second{};
  auto a = actions.action("a", "First", [&] {
    ++first;
  });
  auto b = actions.action("b", "Second", [&] {
    ++second;
  });
  fixture.mount(
    {ui::submenu("Long first header", {ui::menuItem(a)}), ui::submenu("Long second header", {ui::menuItem(b)})}, {},
    {1, 16});
  std::size_t overflow{};
  take(fixture.app->tree().read(fixture.bar.node(), [&](const MenuBar &bar) {
    overflow = bar.overflowedGroupCount();
  }));
  CHECK(overflow == 2);
  take(fixture.bar.activate().result());
  fixture.key(InputKey::END);
  fixture.key(InputKey::DOWN);
  fixture.key(InputKey::DOWN);
  fixture.key(InputKey::ENTER);
  CHECK(fixture.panels() == 2);
  fixture.key(InputKey::ENTER);
  CHECK(second == 1);
  fixture.layout({1, 16});
  fixture.pointer(0);
  fixture.key(InputKey::ENTER);
  fixture.key(InputKey::ENTER);
  CHECK(first == 1);
}

TEST_CASE("menu bar explicit overflow group preserves original source ordinals") {
  MenuBarFixture fixture;
  ui::ActionSet actions;
  int calls{};
  auto leaf = actions.action("leaf", "Leaf", [&] {
    ++calls;
  });
  fixture.mount({ui::submenu("First", {ui::menuItem(leaf)}), ui::submenu("Second", {ui::menuItem(leaf)})}, {}, {5, 16});
  take(fixture.bar.open(1).result());
  CHECK(fixture.panels() == 2);
  fixture.key(InputKey::ENTER);
  CHECK(calls == 1);
}

TEST_CASE("menu bar resize remaps nested source paths into overflow and back") {
  MenuBarFixture fixture;
  ui::ActionSet actions;
  int calls{};
  auto a = actions.action("a", "A", [] {
  });
  auto b = actions.action("b", "B", [&] {
    ++calls;
  });
  fixture.mount({ui::submenu("First", {ui::submenu("Nested", {ui::menuItem(a), ui::menuItem(b)})}),
                 ui::submenu("Second", {ui::menuItem(a)})});
  take(fixture.bar.open(0).result());
  fixture.key(InputKey::RIGHT);
  fixture.key(InputKey::DOWN);
  fixture.layout({3, 16});
  CHECK(fixture.panels() == 3);
  fixture.layout({60, 16});
  CHECK(fixture.panels() == 2);
  fixture.key(InputKey::ENTER);
  CHECK(calls == 1);
}

TEST_CASE("menu bar hover switches only an already-open own activation") {
  MenuBarFixture fixture;
  ui::ActionSet actions;
  auto leaf = actions.action("leaf", "Leaf", [] {
  });
  fixture.mount({ui::submenu("File", {ui::menuItem(leaf)}), ui::submenu("Edit", {ui::menuItem(leaf)})});
  CHECK(fixture.scene->requiresHoverMotion());
  fixture.pointer(7, MouseAction::MOVE, MouseButton::NO_BUTTON);
  CHECK_FALSE(take(fixture.bar.activated()));
  take(fixture.bar.open(0).result());
  fixture.layout();
  fixture.pointer(7, MouseAction::MOVE, MouseButton::NO_BUTTON);
  CHECK(fixture.selected() == 1);
  take(fixture.bar.dismiss().result());
  CHECK(take(fixture.app->router().focused()) == fixture.opener.node());
}

TEST_CASE("menu bar activation phases and explicit application bindings retain existing priority") {
  MenuBarFixture fixture;
  ui::ActionSet actions;
  int first{}, second{};
  auto leaf = actions.action("leaf", "Leaf", [] {
  });
  fixture.mount({ui::submenu("File", {ui::menuItem(leaf)}, U'f')});
  take(fixture.scene->onKey(take(parseShortcut("F6")), [&] {
    ++first;
  }));
  take(fixture.scene->onKey(take(parseShortcut("F6")), [&] {
    ++second;

    return fixture.bar.activate();
  }));
  fixture.key(InputKey::F6, 0, KeyAction::RELEASE);
  fixture.key(InputKey::F6, 0, KeyAction::REPEAT);
  CHECK_FALSE(take(fixture.bar.activated()));
  fixture.key(InputKey::F6);
  CHECK(first == 0);
  CHECK(second == 1);
  fixture.key(InputKey::ENTER, 0, KeyAction::REPEAT);
  CHECK_FALSE(take(fixture.bar.opened()));
  fixture.key(InputKey::ENTER);
  CHECK(take(fixture.bar.opened()));
  fixture.key(InputKey::F6);
  CHECK(second == 1);
}

TEST_CASE("menu bar mount validates finite structure before publishing references") {
  MenuBarFixture fixture;
  ui::ActionSet actions;
  auto leaf = actions.action("leaf", "Leaf", [] {
  });
  auto invalid = ui::mount(*fixture.scene, ui::menuBar(fixture.bar, {ui::menuItem(leaf)}));
  REQUIRE_FALSE(invalid);
  CHECK(treeCause(invalid.error(), TreeError::INVALID_ARGUMENT));
  CHECK(fixture.bar.node() == Node<MenuBar>{});
  MenuBarOptions options;
  options.popup.maxEntries = 1;
  invalid = ui::mount(*fixture.scene, ui::menuBar(fixture.bar, {ui::submenu("File", {ui::menuItem(leaf)})}, options));
  REQUIRE_FALSE(invalid);
  CHECK(treeCause(invalid.error(), TreeError::NODE_LIMIT));
  CHECK(fixture.bar.node() == Node<MenuBar>{});
}

TEST_CASE("menu bar callback may remove the action and logical owner without a continuation borrow") {
  MenuBarFixture fixture;
  ui::ActionSet actions;
  int calls{};
  ui::ActionRef leaf;
  leaf = actions.action("leaf", "Leaf", [&] {
    ++calls;
    take(leaf.remove().result());
    take(fixture.scene->remove(fixture.bar.node()));
  });
  fixture.mount({ui::submenu("File", {ui::menuItem(leaf)})});
  const auto companion = fixture.popup();
  take(fixture.bar.open(0).result());
  fixture.key(InputKey::ENTER);
  CHECK(calls == 1);
  CHECK_FALSE(fixture.app->tree().read(companion, [](const PopupMenu &) {
  }));
  CHECK_FALSE(fixture.bar.activated());
}

TEST_CASE("menu bar local navigation wins only while armed and Tab returns to ordinary traversal") {
  MenuBarFixture fixture;
  ui::ActionSet actions;
  int global{};
  auto leaf = actions.action("leaf", "Leaf", [] {
  });
  fixture.mount({ui::submenu("File", {ui::menuItem(leaf)}), ui::submenu("Edit", {ui::menuItem(leaf)})});
  take(fixture.scene->onKey(take(parseShortcut("Right")), [&] {
    ++global;
  }));
  fixture.key(InputKey::RIGHT);
  CHECK(global == 1);
  take(fixture.bar.activate().result());
  fixture.key(InputKey::RIGHT);
  CHECK(global == 1);
  CHECK(fixture.selected() == 1);
  fixture.key(InputKey::TAB);
  CHECK_FALSE(take(fixture.bar.activated()));
  take(fixture.bar.activate().result());
  fixture.key(InputKey::ENTER);
  fixture.key(InputKey::TAB, 0, KeyAction::PRESS, {.shift = true});
  CHECK_FALSE(take(fixture.bar.activated()));
  CHECK_FALSE(take(fixture.bar.opened()));
}

TEST_CASE("menu bar shared metadata updates retire empty activations without invoking disabled leaves") {
  MenuBarFixture fixture;
  ui::ActionSet actions;
  int calls{};
  auto leaf = actions.action("leaf", "Leaf", [&] {
    ++calls;
  });
  fixture.mount({ui::submenu("File", {ui::menuItem(leaf)})});
  take(fixture.bar.open(0).result());
  auto metadata = *take(leaf.snapshot());
  metadata.enabled = false;
  take(leaf.set(metadata).result());
  fixture.layout();
  CHECK_FALSE(take(fixture.bar.opened()));
  CHECK_FALSE(take(fixture.bar.activated()));
  CHECK(calls == 0);
  metadata.enabled = true;
  metadata.caption = "Rebound caption";
  take(leaf.set(metadata).result());
  fixture.layout();
  take(fixture.bar.open(0).result());
  fixture.key(InputKey::ENTER);
  CHECK(calls == 1);
}

TEST_CASE("menu bar duplicate mnemonics cycle and non-ASCII mnemonic matching remains explicit") {
  MenuBarFixture fixture;
  ui::ActionSet actions;
  auto leaf = actions.action("leaf", "Leaf", [] {
  });
  fixture.mount({ui::submenu("File", {ui::menuItem(leaf)}, U'x'), ui::submenu("Edit", {ui::menuItem(leaf)}, U'x'),
                 ui::submenu("Файл", {ui::menuItem(leaf)}, U'ф')});
  take(fixture.bar.activate().result());
  fixture.key(InputKey::CHARACTER, U'X');
  CHECK(fixture.selected() == 1);
  CHECK_FALSE(take(fixture.bar.opened()));
  fixture.key(InputKey::CHARACTER, U'x');
  CHECK(fixture.selected() == 0);
  fixture.send(TextInputEvent{U'ф', {}});
  CHECK(fixture.selected() == 2);
  CHECK(take(fixture.bar.opened()));
}

TEST_CASE("menu bar leaf cannot run after a failing original-focus notification") {
  MenuBarFixture fixture;
  ui::ActionSet actions;
  int calls{};
  auto leaf = actions.action("leaf", "Leaf", [&] {
    ++calls;
  });
  fixture.mount({ui::submenu("File", {ui::menuItem(leaf)})});
  const auto body = take(fixture.app->tree().inspect(fixture.opener.node())).parent;
  auto target = take(fixture.scene->emplace<Widget>(body));
  bool failReturn{};
  auto binding = take(fixture.app->router().bind(
    target,
    [](Widget &, const RoutedEvent &) {
      return EventReply::IGNORED;
    },
    [&](Widget &, bool active) -> std::expected<void, TreeError> {
      return active && failReturn ? std::unexpected(TreeError::CALLBACK_FAILED) : std::expected<void, TreeError>{};
    }));
  fixture.layout();
  take(fixture.app->router().setFocus(target));
  take(fixture.bar.open(0).result());
  failReturn = true;
  fixture.key(InputKey::ENTER);
  CHECK(calls == 0);
  CHECK_FALSE(take(fixture.bar.opened()));
}

TEST_CASE("menu bar leaf may destroy its scene after complete two-level dismissal") {
  MenuBarFixture fixture;
  ui::ActionSet actions;
  auto leaf = actions.action("leaf", "Leaf", [&] {
    fixture.scene.reset();
  });
  fixture.mount({ui::submenu("File", {ui::menuItem(leaf)})});
  take(fixture.bar.open(0).result());
  fixture.key(InputKey::ENTER);
  CHECK_FALSE(fixture.scene);
  CHECK(leaf.snapshot().error() == TreeError::CLOSED);
}

TEST_CASE("menu bar two owners do not intercept a foreign top modal") {
  MenuBarFixture fixture;
  ui::ActionSet actions;
  ui::Ref<MenuBar> second;
  ui::Ref<Dialog> dialog;
  auto leaf = actions.action("leaf", "Leaf", [] {
  });
  auto body = ui::vbox(ui::menuBar(fixture.bar, {ui::submenu("File", {ui::menuItem(leaf)})}),
                       ui::menuBar(second, {ui::submenu("Other", {ui::menuItem(leaf)})}),
                       ui::button(fixture.opener, "Body").onClick([] {
                       }));
  take(ui::mount(*fixture.scene, ui::overlayHost(std::move(body), ui::dialog(dialog, "Modal", ui::label("Foreign")))));
  fixture.layout();
  take(fixture.scene->focus(fixture.opener.node()));
  take(dialog.open().result());
  fixture.layout();
  auto rejected = fixture.bar.activate().result();
  REQUIRE_FALSE(rejected);
  CHECK(rejected.error() == TreeError::WOULD_BLOCK);
  fixture.pointer(1);
  CHECK_FALSE(take(fixture.bar.opened()));
  CHECK_FALSE(take(second.opened()));
  take(dialog.dismiss().result());
  fixture.layout();
  take(fixture.bar.open(0).result());
  CHECK_FALSE(second.open(0));
  CHECK(take(fixture.bar.opened()));
}

TEST_CASE("menu bar hover can be disabled and external focus ends its saved return") {
  MenuBarFixture fixture;
  ui::ActionSet actions;
  auto leaf = actions.action("leaf", "Leaf", [] {
  });
  MenuBarOptions options;
  options.switchOnHover = false;
  fixture.mount({ui::submenu("File", {ui::menuItem(leaf)}), ui::submenu("Edit", {ui::menuItem(leaf)})}, options);
  CHECK_FALSE(fixture.scene->requiresHoverMotion());
  take(fixture.bar.activate().result());
  take(fixture.scene->focus(fixture.opener.node()));
  fixture.key(InputKey::F2);
  CHECK_FALSE(take(fixture.bar.activated()));
  take(fixture.bar.activate().result());
  take(fixture.bar.dismiss().result());
  CHECK(take(fixture.app->router().focused()) == fixture.opener.node());
}

TEST_CASE("menu bar repeated explicit open preserves the current nested selection") {
  MenuBarFixture fixture;
  ui::ActionSet actions;
  int calls{};
  auto a = actions.action("a", "A", [] {
  });
  auto b = actions.action("b", "B", [&] {
    ++calls;
  });
  fixture.mount({ui::submenu("File", {ui::submenu("Nested", {ui::menuItem(a), ui::menuItem(b)})})});
  take(fixture.bar.open(0).result());
  fixture.key(InputKey::RIGHT);
  fixture.key(InputKey::DOWN);
  take(fixture.bar.open(0).result());
  CHECK(fixture.panels() == 2);
  fixture.key(InputKey::ENTER);
  CHECK(calls == 1);
}

TEST_CASE("menu bar hidden owner revokes effective activation and does not steal body input") {
  MenuBarFixture fixture;
  ui::ActionSet actions;
  auto leaf = actions.action("leaf", "Leaf", [] {
  });
  fixture.mount({ui::submenu("File", {ui::menuItem(leaf)})});
  take(fixture.bar.open(0).result());
  take(fixture.app->tree().setVisible(fixture.bar.node(), false));
  CHECK_FALSE(take(fixture.bar.opened()));
  CHECK_FALSE(take(fixture.bar.activated()));
  CHECK_FALSE(fixture.bar.open(0));
  fixture.key(InputKey::F2);
  CHECK(take(fixture.app->router().focused()) == fixture.opener.node());
}

TEST_CASE("menu bar failed root preparation does not publish a different header") {
  constexpr std::ptrdiff_t MAX_SWITCH_FAILURE_BUDGET = 256;
  std::optional<std::ptrdiff_t> firstSuccess;

  for (std::ptrdiff_t failAt = 0; failAt < MAX_SWITCH_FAILURE_BUDGET; ++failAt) {
    MenuBarFixture fixture;
    ui::ActionSet actions;
    auto leaf = actions.action("leaf", "Leaf", [] {
    });
    fixture.mount({ui::submenu("File", {ui::menuItem(leaf)}), ui::submenu("Edit", {ui::menuItem(leaf)})});
    take(fixture.bar.open(0).result());
    allocationTest::remaining = failAt;
    auto result = fixture.bar.open(1).result();
    allocationTest::remaining = -1;
    std::optional<std::size_t> logical;
    take(fixture.app->tree().read(fixture.popup(), [&](const PopupMenu &menu) {
      logical = ui::detail::MenuBarAccess::logicalGroup(menu);
    }));
    CHECK(fixture.selected() == logical);

    if (!result) {
      CHECK(treeCause(result.error(), TreeError::NO_MEMORY));
    } else {
      firstSuccess = failAt;

      break;
    }
  }
  REQUIRE(firstSuccess);
  std::cout << "MenuBar switch first-success allocation budget=" << *firstSuccess << '\n';
}

TEST_CASE("menu bar mount allocation failures preserve unpublished references and allow a fresh mount") {
  constexpr std::ptrdiff_t MAX_MOUNT_FAILURE_BUDGET = 2048;
  std::optional<std::ptrdiff_t> firstSuccess;

  for (std::ptrdiff_t failAt = 0; failAt < MAX_MOUNT_FAILURE_BUDGET; ++failAt) {
    MenuBarFixture fixture;
    ui::ActionSet actions;
    auto leaf = actions.action("leaf", "Leaf", [] {
    });
    auto recipe = ui::menuBar(fixture.bar, {ui::submenu("File", {ui::menuItem(leaf)})});
    allocationTest::remaining = failAt;
    auto result = ui::mount(*fixture.scene, std::move(recipe));
    allocationTest::remaining = -1;

    if (result) {
      firstSuccess = failAt;

      break;
    }
    INFO(failAt);
    const auto *style = std::get_if<StyleError>(&result.error().cause);
    CHECK((treeCause(result.error(), TreeError::NO_MEMORY) || (style && style->cause == TreeError::NO_MEMORY)));
    CHECK(fixture.bar.node() == Node<MenuBar>{});
    REQUIRE(leaf.snapshot());
    ui::Ref<MenuBar> replacement;
    take(ui::mount(*fixture.scene, ui::menuBar(replacement, {ui::submenu("File", {ui::menuItem(leaf)})})));
  }
  REQUIRE(firstSuccess);
  std::cout << "MenuBar mount first-success allocation budget=" << *firstSuccess << '\n';
}

TEST_CASE("menu bar ordinary focus arms only on local input after explicit application shortcuts") {
  MenuBarFixture fixture;
  ui::ActionSet actions;
  auto leaf = actions.action("leaf", "Leaf", [] {
  });
  fixture.mount({ui::submenu("File", {ui::menuItem(leaf)}), ui::submenu("Edit", {ui::menuItem(leaf)})});
  take(fixture.scene->focus(fixture.bar.node()));
  CHECK_FALSE(take(fixture.bar.activated()));
  fixture.key(InputKey::ENTER, 0, KeyAction::REPEAT);
  CHECK_FALSE(take(fixture.bar.activated()));
  int global{};
  take(fixture.scene->onKey(take(parseShortcut("Right")), [&] {
    ++global;
  }));
  fixture.key(InputKey::RIGHT);
  CHECK(global == 1);
  CHECK_FALSE(take(fixture.bar.activated()));
  fixture.key(InputKey::ENTER);
  CHECK(take(fixture.bar.opened()));
  fixture.key(InputKey::ESCAPE);
  CHECK_FALSE(take(fixture.bar.activated()));
  CHECK(take(fixture.app->router().focused()) == fixture.bar.node());
  fixture.key(InputKey::TAB);
  CHECK(take(fixture.app->router().focused()) == fixture.opener.node());
}

TEST_CASE("menu bar overflow group and leaf are both reachable by pointer") {
  MenuBarFixture fixture;
  ui::ActionSet actions;
  int calls{};
  auto leaf = actions.action("leaf", "Leaf", [&] {
    ++calls;
  });
  fixture.mount({ui::submenu("A header wider than the bar", {ui::menuItem(leaf)}),
                 ui::submenu("Another long header", {ui::menuItem(leaf)})},
                {}, {18, 16});
  fixture.pointer(17);
  fixture.layout({18, 16});
  auto panels = fixture.paintedPanels();
  REQUIRE(panels.size() == 1);
  fixture.clickPanel(panels.front());
  fixture.layout({18, 16});
  panels = fixture.paintedPanels();
  REQUIRE(panels.size() == 2);
  fixture.clickPanel(panels.back());
  CHECK(calls == 1);
  CHECK_FALSE(take(fixture.bar.activated()));
  CHECK(take(fixture.app->router().focused()) == fixture.opener.node());
}

TEST_CASE("menu bar zero-width resize revokes the popup and restores without reopening") {
  MenuBarFixture fixture;
  ui::ActionSet actions;
  auto leaf = actions.action("leaf", "Leaf", [] {
  });
  fixture.mount({ui::submenu("File", {ui::menuItem(leaf)})});
  auto record = take(ui::detail::MenuBarAccess::record(*fixture.scene, fixture.bar.node()));
  take(fixture.bar.open(0).result());
  fixture.layout({0, 16});
  CHECK_FALSE(take(fixture.bar.opened()));
  CHECK_FALSE(take(fixture.bar.activated()));
  CHECK_FALSE(take(fixture.app->tree().inspect(record->layer)).visible);
  fixture.layout({60, 16});
  CHECK_FALSE(take(fixture.bar.opened()));
  take(fixture.bar.open(0).result());
  CHECK(take(fixture.bar.opened()));
}

TEST_CASE("menu bar hidden owner retires popup pixels through prepare and stays closed when shown") {
  MenuBarFixture fixture;
  ui::ActionSet actions;
  auto leaf = actions.action("leaf", "Leaf", [] {
  });
  fixture.mount({ui::submenu("File", {ui::menuItem(leaf)})});
  auto record = take(ui::detail::MenuBarAccess::record(*fixture.scene, fixture.bar.node()));
  take(fixture.bar.open(0).result());
  fixture.layout();
  take(fixture.app->tree().setVisible(fixture.bar.node(), false));
  fixture.layout();
  CHECK_FALSE(take(fixture.app->tree().inspect(record->layer)).visible);
  CHECK_FALSE(take(fixture.bar.opened()));
  CHECK_FALSE(take(fixture.bar.activated()));
  take(fixture.app->tree().setVisible(fixture.bar.node(), true));
  fixture.layout();
  CHECK_FALSE(take(fixture.bar.opened()));
  CHECK_FALSE(take(fixture.bar.activated()));
  take(fixture.bar.open(0).result());
  CHECK(take(fixture.bar.opened()));
}

TEST_CASE("menu bar activation allocation failures leave a retryable focus session") {
  constexpr std::ptrdiff_t MAX_ACTIVATION_FAILURE_BUDGET = 256;
  std::optional<std::ptrdiff_t> firstSuccess;

  for (std::ptrdiff_t failAt = 0; failAt < MAX_ACTIVATION_FAILURE_BUDGET; ++failAt) {
    MenuBarFixture fixture;
    ui::ActionSet actions;
    auto leaf = actions.action("leaf", "Leaf", [] {
    });
    fixture.mount({ui::submenu("File", {ui::menuItem(leaf)})});
    allocationTest::remaining = failAt;
    auto result = fixture.bar.activate().result();
    allocationTest::remaining = -1;

    if (!result) {
      CHECK(result.error() == TreeError::NO_MEMORY);
    }
    take(fixture.bar.activate().result());
    take(fixture.bar.dismiss().result());
    CHECK_FALSE(take(fixture.bar.activated()));
    CHECK(take(fixture.app->router().focused()) == fixture.opener.node());

    if (result) {
      firstSuccess = failAt;

      break;
    }
  }
  REQUIRE(firstSuccess);
  std::cout << "MenuBar activation first-success allocation budget=" << *firstSuccess << '\n';
}

TEST_CASE("menu bar dismissal allocation failures preserve retryable focus ownership") {
  constexpr std::ptrdiff_t MAX_DISMISSAL_FAILURE_BUDGET = 256;
  std::optional<std::ptrdiff_t> firstSuccess;

  for (std::ptrdiff_t failAt = 0; failAt < MAX_DISMISSAL_FAILURE_BUDGET; ++failAt) {
    MenuBarFixture fixture;
    ui::ActionSet actions;
    auto leaf = actions.action("leaf", "Leaf", [] {
    });
    fixture.mount({ui::submenu("File", {ui::menuItem(leaf)})});
    take(fixture.bar.open(0).result());
    fixture.layout();
    allocationTest::remaining = failAt;
    auto result = fixture.bar.dismiss().result();
    allocationTest::remaining = -1;

    if (!result) {
      CHECK(treeCause(result.error(), TreeError::NO_MEMORY));
    }
    take(fixture.bar.dismiss().result());
    CHECK_FALSE(take(fixture.bar.activated()));
    CHECK_FALSE(take(fixture.bar.opened()));
    CHECK(take(fixture.app->router().focused()) == fixture.opener.node());

    if (result) {
      firstSuccess = failAt;

      break;
    }
  }
  REQUIRE(firstSuccess);
  std::cout << "MenuBar dismissal first-success allocation budget=" << *firstSuccess << '\n';
}

TEST_CASE("menu bar whole application hover converges when changing popup root dimensions") {
  example::ReplayTerminal terminal({{40, "\x1b[17~", {}},
                                    {80, "\r", {}},
                                    {120, "\x1b[B", {}},
                                    {160, "\x1b[<35;9;1M", {}},
                                    {200, "\r", {}},
                                    {240, "c", {}},
                                    {300, "\x11", {}}},
                                   360, {100, 27});
  ui::SceneOptions runtime;
  runtime.clock = terminal.clock();
  ui::Ref<MenuBar> bar;
  ui::Ref<Label> status;
  ui::ActionSet actions;
  int csvCalls{};
  auto save = actions.action("save", "Save", [] {
  });
  auto copy = actions.action("copy", "Save a copy", [] {
  });
  auto csv = actions.action("csv", "CSV", [&] {
    ++csvCalls;
    status.text() = "Export: CSV";
  });
  auto markdown = actions.action("markdown", "Markdown", [] {
  });
  auto other = actions.action("other", "Other", [] {
  });
  MenuBarOptions options;
  options.headerGap = 1;
  options.overflowText = "More";
  options.popup.maximumPanelSize = {44, 15};
  auto owner = ui::scene(
    ui::vbox(
      ui::menuBar(
        bar,
        {ui::submenu("File", {ui::menuItem(save, U's'), ui::menuItem(copy, U'a'), ui::menuItem(other, U'q')}, U'f'),
         ui::submenu("Export / Экспорт",
                     {ui::submenu("Format", {ui::menuItem(markdown, U'm'), ui::menuItem(csv, U'c')}, U'f')}, U'e'),
         ui::submenu("View", {ui::menuItem(other)}, U'v'), ui::submenu("Help / Справка", {ui::menuItem(other)}, U'h')},
        options),
      ui::label("MenuBar | shared actions and overflow"),
      ui::lineEdit("Quarterly report").framed("rounded", "Document"), ui::hbox(ui::button(save), ui::button(copy)),
      ui::label(status, "Ready")),
    runtime);
  ManagedScene *managed{};
  owner.configure([&](ManagedScene &scene) {
    managed = &scene;
  });
  owner.onKey("F6", [&, bar] {
    const auto geometry = take(managed->geometry(bar.node()));
    const auto fileWidth = take(GraphemeText::from("File", {})).measure() + options.headerPadding * 2;
    const auto hoverColumn = geometry.surface.origin().x + fileWidth + options.headerGap + options.headerPadding;
    CHECK(hoverColumn == 8);
    CHECK(geometry.surface.origin().y == 0);
    std::cout << "MenuBar whole-runtime hover zero-based column=" << hoverColumn
              << " row=" << geometry.surface.origin().y << '\n';

    return bar.activate();
  });
  owner.onKey("Ctrl+Q", ui::quit);
  const auto result = owner.run(terminal);

  if (!result) {
    std::cerr << "whole-runtime hover failed cause variant=" << result.error().cause.index() << '\n';
  }
  REQUIRE(result);
  CHECK(terminal.closed);
  CHECK(csvCalls == 1);
}

TEST_CASE("menu bar whole application retains local open intent through resize in one control batch") {
  example::ReplayTerminal terminal(
    {{40, "\x1b[17~", {}}, {80, "\x1b[B", CellSize{71, 19}}, {140, "s", {}}, {200, "\x11", {}}}, 260, {80, 24});
  ui::SceneOptions runtime;
  runtime.clock = terminal.clock();
  ui::Ref<MenuBar> bar;
  ui::ActionSet actions;
  int calls{};
  auto save = actions.action("save", "Save", [&] {
    ++calls;
  });
  auto owner = ui::scene(
    ui::vbox(ui::menuBar(bar, {ui::submenu("File", {ui::menuItem(save, U's')})}), ui::lineEdit("Body")), runtime);
  owner.onKey("F6", [bar] {
    return bar.activate();
  });
  owner.onKey("Ctrl+Q", ui::quit);
  const auto result = owner.run(terminal);
  REQUIRE(result);
  CHECK(terminal.closed);
  CHECK(calls == 1);
}

TEST_CASE("menu bar focus recovery consumes input after a callback closes its scene") {
  MenuBarFixture fixture;
  ui::ActionSet actions;
  ui::Ref<Dialog> dialog;
  auto leaf = actions.action("leaf", "Leaf", [] {
  });
  take(ui::mount(*fixture.scene,
                 ui::overlayHost(ui::vbox(ui::menuBar(fixture.bar, {ui::submenu("File", {ui::menuItem(leaf)})}),
                                          ui::button(fixture.opener, "Body").onClick([] {
                                          })),
                                 ui::dialog(dialog, "Foreign", ui::label("Foreign body")))));
  const auto body = take(fixture.app->tree().inspect(fixture.opener.node())).parent;
  const auto origin = take(fixture.scene->emplace<Widget>(body));
  bool closing{}, called{};
  auto binding = take(fixture.app->router().bind(
    origin,
    [](Widget &, const RoutedEvent &) {
      return EventReply::IGNORED;
    },
    [&](Widget &, bool active) -> std::expected<void, TreeError> {
      if (active && closing) {
        called = true;
        take(fixture.scene->close());
      }

      return {};
    }));
  fixture.layout();
  take(fixture.app->router().setFocus(origin));
  take(dialog.open().result());
  fixture.layout();
  take(fixture.app->tree().setVisible(dialog.node(), false));
  closing = true;
  const auto result = fixture.scene->input(*fixture.app, KeyEvent{InputKey::F2});
  CHECK(called);
  REQUIRE(result);
  CHECK(*result);
}

TEST_CASE("menu bar headers do not intercept opaque popup borders at tiny viewport heights") {
  for (const auto height : {1, 2, 3}) {
    for (const bool nested : {false, true}) {
      INFO(height, nested);
      MenuBarFixture fixture;
      ui::ActionSet actions;
      auto leaf = actions.action("leaf", "A long popup caption", [] {
      });
      const auto child = nested ? ui::submenu("A long nested caption", {ui::menuItem(leaf)}) : ui::menuItem(leaf);
      fixture.mount({ui::submenu("File", {child}), ui::submenu("Export", {ui::menuItem(leaf)})}, {}, {24, height});
      take(fixture.bar.open(0).result());

      if (nested) {
        fixture.key(InputKey::RIGHT);
      }
      fixture.layout({24, height});
      auto panels = fixture.paintedPanels(height == 1);
      const CellPoint selectedHeader{1, 0};
      REQUIRE(std::ranges::any_of(panels, [&](auto rectangle) {
        return rectangle.contains(selectedHeader);
      }));
      fixture.pointer(selectedHeader.x);
      CHECK(take(fixture.bar.opened()));
      fixture.layout({24, height});
      take(fixture.bar.open(0).result());

      if (nested) {
        fixture.key(InputKey::RIGHT);
      }
      fixture.layout({24, height});
      panels = fixture.paintedPanels(height == 1);
      const CellPoint otherHeader{8, 0};
      REQUIRE(std::ranges::any_of(panels, [&](auto rectangle) {
        return rectangle.contains(otherHeader);
      }));
      fixture.pointer(otherHeader.x, MouseAction::MOVE, MouseButton::NO_BUTTON);
      CHECK(fixture.selected() == 0);
    }
  }
}

TEST_CASE("menu bar transparent popup gaps retain uncovered header hover") {
  MenuBarFixture fixture;
  ui::ActionSet actions;
  auto leaf = actions.action("leaf", "X", [] {
  });
  fixture.mount(
    {ui::submenu("AA", {ui::submenu("", {ui::menuItem(leaf)})}), ui::submenu("BBBBBBBB", {ui::menuItem(leaf)})}, {},
    {30, 3});
  take(fixture.bar.open(0).result());
  fixture.key(InputKey::RIGHT);
  fixture.layout({30, 3});
  const auto panels = fixture.paintedPanels();
  REQUIRE(panels.size() == 2);
  const CellPoint gap{panels.front().right(), 0};
  REQUIRE_FALSE(std::ranges::any_of(panels, [&](auto rectangle) {
    return rectangle.contains(gap);
  }));
  REQUIRE(gap.x >= 4);
  REQUIRE(gap.x < 14);
  fixture.pointer(gap.x, MouseAction::MOVE, MouseButton::NO_BUTTON);
  CHECK(fixture.selected() == 1);
  CHECK(take(fixture.bar.opened()));
}

TEST_CASE("menu bar focus recovery may destroy its scene or remove its owner") {
  for (const bool destroyScene : {false, true}) {
    MenuBarFixture fixture;
    ui::ActionSet actions;
    ui::Ref<Dialog> dialog;
    auto leaf = actions.action("leaf", "Leaf", [] {
    });
    take(ui::mount(*fixture.scene,
                   ui::overlayHost(ui::vbox(ui::menuBar(fixture.bar, {ui::submenu("File", {ui::menuItem(leaf)})}),
                                            ui::button(fixture.opener, "Body").onClick([] {
                                            })),
                                   ui::dialog(dialog, "Foreign", ui::label("Foreign body")))));
    const auto body = take(fixture.app->tree().inspect(fixture.opener.node())).parent;
    const auto origin = take(fixture.scene->emplace<Widget>(body));
    bool retiring{}, called{};
    auto binding = take(fixture.app->router().bind(
      origin,
      [](Widget &, const RoutedEvent &) {
        return EventReply::IGNORED;
      },
      [&](Widget &, bool active) -> std::expected<void, TreeError> {
        if (active && retiring) {
          called = true;

          if (destroyScene) {
            fixture.scene.reset();
          } else {
            take(fixture.scene->remove(fixture.bar.node()));
          }
        }

        return {};
      }));
    fixture.layout();
    take(fixture.app->router().setFocus(origin));
    take(dialog.open().result());
    fixture.layout();
    take(fixture.app->tree().setVisible(dialog.node(), false));
    retiring = true;
    const auto result = fixture.scene->input(*fixture.app, KeyEvent{InputKey::F2});
    CHECK(called);
    REQUIRE(result);

    if (destroyScene) {
      CHECK(*result);
      CHECK_FALSE(fixture.scene);
    } else {
      CHECK_FALSE(fixture.bar.activated());
    }
  }
}

TEST_CASE("menu bar pending local open cancels on Escape owner revision and a new session") {
  for (int cancellation = 0; cancellation < 3; ++cancellation) {
    MenuBarFixture fixture;
    ui::ActionSet actions;
    auto leaf = actions.action("leaf", "Leaf", [] {
    });
    fixture.mount({ui::submenu("File", {ui::menuItem(leaf)})});
    take(fixture.bar.activate().result());
    take(fixture.app->tree().invalidate(fixture.scene->root(), Invalidation::LAYOUT));
    fixture.key(InputKey::DOWN);
    auto record = take(ui::detail::MenuBarAccess::record(*fixture.scene, fixture.bar.node()));
    REQUIRE(record->pending);

    if (cancellation == 0) {
      fixture.key(InputKey::ESCAPE);
    } else if (cancellation == 1) {
      take(fixture.app->tree().setVisible(fixture.bar.node(), false));
      take(fixture.app->tree().setVisible(fixture.bar.node(), true));
    } else {
      take(fixture.bar.dismiss().result());
      take(fixture.bar.activate().result());
    }
    fixture.layout();
    CHECK_FALSE(record->pending);
    CHECK_FALSE(take(fixture.bar.opened()));
  }
}

TEST_CASE("menu bar checked public open does not adopt the local pending policy") {
  MenuBarFixture fixture;
  ui::ActionSet actions;
  auto leaf = actions.action("leaf", "Leaf", [] {
  });
  fixture.mount({ui::submenu("File", {ui::menuItem(leaf)})});
  take(fixture.bar.activate().result());
  take(fixture.app->tree().invalidate(fixture.scene->root(), Invalidation::LAYOUT));
  const auto opened = fixture.bar.open(0).result();
  REQUIRE_FALSE(opened);
  CHECK(treeCause(opened.error(), TreeError::WOULD_BLOCK));
  fixture.layout();
  CHECK_FALSE(take(fixture.bar.opened()));
}

TEST_CASE("menu bar pending local open is retired by a foreign modal") {
  MenuBarFixture fixture;
  ui::ActionSet actions;
  ui::Ref<Dialog> dialog;
  auto leaf = actions.action("leaf", "Leaf", [] {
  });
  take(ui::mount(*fixture.scene,
                 ui::overlayHost(ui::vbox(ui::menuBar(fixture.bar, {ui::submenu("File", {ui::menuItem(leaf)})}),
                                          ui::button(fixture.opener, "Body").onClick([] {
                                          })),
                                 ui::dialog(dialog, "Foreign", ui::label("Foreign body")))));
  fixture.layout();
  take(fixture.scene->focus(fixture.opener.node()));
  take(fixture.bar.activate().result());
  take(fixture.app->tree().invalidate(fixture.scene->root(), Invalidation::LAYOUT));
  fixture.key(InputKey::ENTER);
  auto record = take(ui::detail::MenuBarAccess::record(*fixture.scene, fixture.bar.node()));
  REQUIRE(record->pending);
  take(fixture.scene->prepare(*fixture.app, {60, 16}));
  take(fixture.app->tree().frame([&] {
    const auto bounds = take(CellRect::from({}, {60, 16}));
    take(layoutTree(fixture.app->tree(), take(fixture.app->tree().root()), bounds, bounds));
  }));
  take(dialog.open().result());
  fixture.layout();
  CHECK_FALSE(record->pending);
  CHECK(take(dialog.opened()));
  CHECK_FALSE(take(fixture.bar.opened()));
  take(dialog.dismiss().result());
  fixture.layout();
  CHECK_FALSE(take(fixture.bar.opened()));
}

TEST_CASE("menu bar open revalidates its header after a focus callback changes layout") {
  MenuBarFixture fixture;
  ui::ActionSet actions;
  auto leaf = actions.action("leaf", "Leaf", [] {
  });
  fixture.mount({ui::submenu("File", {ui::menuItem(leaf)}), ui::submenu("Edit", {ui::menuItem(leaf)}),
                 ui::submenu("View", {ui::menuItem(leaf)})});

  const auto body = take(fixture.app->tree().inspect(fixture.opener.node())).parent;
  const auto origin = take(fixture.scene->emplace<Widget>(body));
  bool resize{}, resized{};
  auto binding = take(fixture.app->router().bind(
    origin,
    [](Widget &, const RoutedEvent &) {
      return EventReply::IGNORED;
    },
    [&](Widget &, bool active) -> std::expected<void, TreeError> {
      if (!active && resize) {
        resized = true;

        return fixture.app->tree().edit(fixture.bar.node(), [&](MenuBar &bar) {
          take(bar.arrange(take(CellRect::from({}, {1, 1}))));
        });
      }

      return {};
    }));
  fixture.layout();

  const auto owner = take(fixture.scene->geometry(fixture.bar.node()));

  take(fixture.app->router().setFocus(origin));
  resize = true;

  const auto result = fixture.bar.open(2).result();

  CHECK(resized);
  REQUIRE(result);
  CHECK(take(fixture.bar.opened()));
  CHECK_FALSE(fixture.selected());

  const auto anchor = take(ui::detail::MenuBarAccess::anchor(*fixture.scene, fixture.bar.node()));

  CHECK(anchor.surface.origin() == owner.surface.origin());
  CHECK(anchor.surface.size() == CellSize{1, 1});
  take(fixture.app->tree().read(fixture.popup(), [](const PopupMenu &popup) {
    CHECK(ui::detail::MenuBarAccess::logicalGroup(popup) == 2);
  }));
}

TEST_CASE("menu bar a new explicit activation selects the first eligible header and an active one stays put") {
  for (const bool showFirst : {true, false}) {
    INFO(showFirst);
    MenuBarFixture fixture;
    ui::ActionSet actions;
    auto leaf = actions.action("leaf", "Leaf", [] {
    });
    auto first = ui::submenu("File", {ui::menuItem(leaf)});
    first.visible = showFirst;

    fixture.mount({first, ui::submenu("Edit", {ui::menuItem(leaf)}), ui::submenu("View", {ui::menuItem(leaf)})});
    take(fixture.bar.open(2).result());
    take(fixture.bar.dismiss().result());
    take(fixture.bar.activate().result());

    CHECK(fixture.selected() == (showFirst ? 0 : 1));

    fixture.key(InputKey::RIGHT);

    const auto selected = fixture.selected();

    take(fixture.bar.activate().result());
    CHECK(fixture.selected() == selected);
    take(fixture.bar.dismiss().result());
    CHECK(take(fixture.app->router().focused()) == fixture.opener.node());
  }
}
