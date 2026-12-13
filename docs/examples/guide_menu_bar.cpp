// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/ui.hpp>

/** @brief Share commands between a horizontal menu, a button and explicit shortcuts.
 * @return Standard checked runner status after terminal restoration.
 */
int main() {
  using namespace portals;

  // clang-format off
  return [] {
    ui::Ref<MenuBar> bar;
    ui::Ref<Label> status;
    ui::ActionSet actions;
    auto save = actions.action("save", "Save", [status] { status.text() = "Saved"; });
    auto copy = actions.action("copy", "Save a copy", [status] { status.text() = "Copy saved"; });
    auto quit = actions.action("quit", "Quit", ui::quit);

    return ui::scene(ui::vbox(
      ui::menuBar(bar, {
        ui::submenu("File", {ui::menuItem(save, U's'), ui::menuItem(copy, U'a'),
                             ui::menuItem(quit, U'q')}, U'f'),
        ui::submenu("Tools", {ui::menuItem(copy, U'c')}, U't')}),
      ui::lineEdit("Edit here; the menu returns focus after dismissal"),
      ui::button(save).fitWidth(),
      ui::label(status, "Ready"),
      ui::label("F6: menu | Ctrl+S: save | F10: quit")))
      | ui::onKey("F6", [bar] { return bar.activate(); })
      | ui::onKey("Ctrl+S", save)
      | ui::onKey("F10 | Ctrl+C", quit);
  } | ui::runApp();
  // clang-format on
}
