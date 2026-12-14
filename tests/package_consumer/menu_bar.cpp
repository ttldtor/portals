// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/menu_bar.hpp>
#include <portals/ui.hpp>
#include <portals/ui_menu_bar.hpp>

#include "tests/support/examples/replay/terminal.hpp"

#include <iostream>

int main() {
  using namespace portals;

  example::ReplayTerminal terminal({{40, "\x1b[17~fs", {}}, {90, "\x11", {}}}, 120, {60, 12});
  ui::SceneOptions options;
  options.clock = terminal.clock();
  ui::Ref<MenuBar> bar;
  ui::ActionSet actions;
  int calls{};
  auto save = actions.action("save", "Save", [&calls] {
    ++calls;
  });
  auto owner = ui::scene(ui::vbox(ui::menuBar(bar, {ui::submenu("File", {ui::menuItem(save, U's')}, U'f')}),
                                  ui::lineEdit("Draft"), ui::button(save)),
                         options) |
               ui::onKey("F6",
                         [bar] {
                           return bar.activate();
                         }) |
               ui::onKey("Ctrl+Q", ui::quit);
  const auto result = owner.run(terminal);

  if (!result || !terminal.closed || calls != 1) {
    std::cerr << "MenuBar consumer: run=" << static_cast<bool>(result) << " closed=" << terminal.closed
              << " calls=" << calls << '\n';

    return 1;
  }
  std::cout << "Installed MenuBar: one activation, one shared action, closed terminal\n";

  return 0;
}
