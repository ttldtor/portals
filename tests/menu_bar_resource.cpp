// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>
#include <portals/ui.hpp>
#include <portals/ui_style.hpp>

#include <array>

#include "support/examples/replay/terminal.hpp"

using namespace portals;

TEST_CASE("loaded menu bar retains local actions and the actual recipe host requirement") {
  ui::Ref<MenuBar> bar;
  int calls{};
  auto resources = [&] {
    ui::ActionSet local;
    auto save = local.action("save", "Save", [&calls] {
      ++calls;
    });

    return ui::SceneResourceOptions{}.menuBar("ApplicationMenu", bar,
                                              {ui::submenu("File", {ui::menuItem(save, U's')}, U'f')});
  }();
  example::ReplayTerminal terminal({{40, "\x1b[17~\rs", {}}, {90, "\x11", {}}}, 120, {60, 12});
  ui::SceneOptions runtime;
  runtime.clock = terminal.clock();
  auto owner = ui::scene(ui::resource(R"scene(
    VBox {
      ApplicationMenu#main-menu { classes="application-menu" }
      LineEdit { "Draft" }
    }
  )scene",
                                      resources),
                         runtime);
  auto named = owner.get<MenuBar>("main-menu");
  bool sameIdentity{}, hoverInterest{};
  owner.configure([&](ManagedScene &scene) {
    sameIdentity = bar.node() != Node<MenuBar>{} && named.node() == bar.node();
    hoverInterest = scene.requiresHoverMotion();
  });
  auto application = std::move(owner) |
                     ui::onKey("F6",
                               [bar] {
                                 return bar.activate();
                               }) |
                     ui::onKey("Ctrl+Q", ui::quit);
  const auto result = application.run(terminal);
  REQUIRE(result);
  CHECK(terminal.closed);
  CHECK(sameIdentity);
  CHECK(hoverInterest);
  CHECK(calls == 1);
}

TEST_CASE("loaded menu bar rejects unsupported text before publishing a reference") {
  ui::ActionSet actions;
  auto leaf = actions.action("leaf", "Leaf", [] {
  });
  ui::Ref<MenuBar> bar;
  ui::SceneResourceOptions resources;
  resources.menuBar("ApplicationMenu", bar, {ui::submenu("File", {ui::menuItem(leaf)})});
  auto owner = ui::scene("VBox{ApplicationMenu{\"Not a group replacement\"}}", resources);
  const auto result = owner.prepareChecked();
  REQUIRE_FALSE(result);
  REQUIRE(result.error().sceneResource);
  CHECK(result.error().sceneResource->code == SceneResourceErrorCode::UNKNOWN_PROPERTY);
  CHECK(bar.node() == Node<MenuBar>{});
}

TEST_CASE("menu bar resource registration has bounded span admission and sticky errors") {
  ui::ActionSet actions;
  auto leaf = actions.action("leaf", "Leaf", [] {
  });
  ui::Ref<MenuBar> bar;
  const std::array groups{ui::submenu("File", {ui::menuItem(leaf)}), ui::submenu("Edit", {ui::menuItem(leaf)})};
  MenuBarOptions limits;
  limits.maxGroups = 1;
  ui::SceneResourceOptions resources;
  const auto registered = resources.registry.menuBar("ApplicationMenu", bar, std::span(groups), limits);
  REQUIRE_FALSE(registered);
  CHECK(registered.error() == SceneResourceErrorCode::NODE_LIMIT);

  int factories{};
  resources.menuBar("VBox", bar, {ui::submenu("File", {ui::menuItem(leaf)})});
  REQUIRE(resources.registry.add<Label>("Counted", [&factories](ui::SceneResourceArguments) {
    ++factories;

    return ui::label("Counted");
  }));
  auto owner = ui::scene("Counted{}", resources);
  const auto result = owner.prepareChecked();
  REQUIRE_FALSE(result);
  REQUIRE(result.error().sceneResource);
  CHECK(result.error().sceneResource->code == SceneResourceErrorCode::DUPLICATE_TYPE);
  CHECK(factories == 0);
  CHECK(bar.node() == Node<MenuBar>{});
}

TEST_CASE("menu bar resource preserves native selectors and loaded sizing") {
  ui::ActionSet actions;
  auto leaf = actions.action("leaf", "Leaf", [] {
  });
  ui::Ref<MenuBar> bar;
  ui::SceneResourceOptions resources;
  resources.menuBar("ApplicationMenu", bar, {ui::submenu("File", {ui::menuItem(leaf)})});
  example::ReplayTerminal terminal({{40, "\x1b[18~", {}}, {90, "\x11", {}}}, 120, {60, 12});
  ui::SceneOptions runtime;
  runtime.clock = terminal.clock();
  Application *application{};
  bool styled{}, sized{};
  auto owner = ui::scene(ui::resource("VBox{ApplicationMenu#menu{classes=\"accent\" width=24}}", resources), runtime) |
               ui::style("MenuBar#menu.accent{foreground:#123456;}");
  owner.configure([&](ManagedScene &, Application &app) {
    application = &app;
  });
  auto ready = std::move(owner) |
               ui::onKey("F7",
                         [&] {
                           auto geometry = bar.geometry();
                           sized = geometry && geometry->local.size() == CellSize{24, 1};
                           auto read = application->tree().read(bar.node(), [&](const MenuBar &widget) {
                             styled = widget.computedStyle() &&
                                      widget.computedStyle()->normal.foreground == RgbColor{0x12, 0x34, 0x56};
                           });

                           if (!read) {
                             styled = false;
                           }
                         }) |
               ui::onKey("Ctrl+Q", ui::quit);
  REQUIRE(ready.run(terminal));
  CHECK(terminal.closed);
  CHECK(styled);
  CHECK(sized);
}
