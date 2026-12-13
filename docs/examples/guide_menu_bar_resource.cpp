// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/ui.hpp>

/** @brief Bind code-owned commands to a resource-owned horizontal presentation.
 * @return Standard checked runner status after terminal restoration.
 */
int main() {
  using namespace portals;

  // clang-format off
  return [] {
    ui::Ref<MenuBar> bar;
    ui::ActionSet actions;
    auto quit = actions.action("quit", "Quit", ui::quit);
    ui::SceneResourceOptions options;
    options.menuBar("MainMenu", bar, {ui::submenu("File", {ui::menuItem(quit, U'q')}, U'f')});

    return ui::scene(R"scene(
      VBox {
        MainMenu#main-menu { classes="application-menu" }
        LineEdit { "Edit here, then open the menu to test focus return" }
        Label { "F6: menu | F10: quit" }
      }
    )scene", options)
      | ui::onKey("F6", [bar] { return bar.activate(); })
      | ui::onKey("F10 | Ctrl+C", quit);
  } | ui::runApp();
  // clang-format on
}
