// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/ui.hpp>
#include <portals/ui_style.hpp>

/** @brief Try nested menus, narrow-window overflow, shared actions and two palettes.
 * @return Standard checked runner status after terminal restoration.
 */
int main() {
  using namespace portals;

  // clang-format off
  return [] {
    ui::Ref<MenuBar> bar;
    ui::Ref<Label> status;
    ui::Ref<ThemeSelector> themes;
    ui::ActionSet actions;
    auto save = actions.action("save", "Save", [status] { status.text() = "Document saved"; });
    auto copy = actions.action("copy", "Save a copy", [status] { status.text() = "Copy saved"; });
    auto markdown = actions.action("markdown", "Markdown", [status] { status.text() = "Export: Markdown"; });
    auto csv = actions.action("csv", "CSV", [status] { status.text() = "Export: CSV"; });
    auto theme = actions.action("theme", "Choose theme", [themes] { return themes.requestOpen(); });
    auto about = actions.action("about", "About this example", [status] {
      status.text() = "MenuBar demonstration; commands update this preview without writing files";
    });
    auto quit = actions.action("quit", "Quit", ui::quit);
    MenuBarOptions options;
    options.headerGap = 1;
    options.overflowText = "More";
    options.popup.maximumPanelSize = {44, 15};

    return ui::scene(ui::vbox(
      ui::menuBar(bar, {
        ui::submenu("File", {ui::menuItem(save, U's'), ui::menuItem(copy, U'a'),
                             ui::menuItem(quit, U'q')}, U'f'),
        ui::submenu("Export / Экспорт", {
          ui::submenu("Format", {ui::menuItem(markdown, U'm'), ui::menuItem(csv, U'c')}, U'f')}, U'e'),
        ui::submenu("View", {ui::menuItem(theme, U't')}, U'v'),
        ui::submenu("Help / Справка", {ui::menuItem(about, U'a')}, U'h')}, options),
      ui::hbox(ui::label("MenuBar | shared actions and overflow"), ui::spacer(),
               ui::button("Themes", [themes] { return themes.requestOpen(); }).fitWidth()),
      ui::lineEdit("Quarterly report").framed("rounded", "Document"),
      ui::hbox(ui::button(save).fitWidth(), ui::button(copy).fitWidth()),
      ui::label(status, "Ready. Try File, Export / Format, then a narrow window."),
      ui::label("F6: menu | arrows: navigate | Enter: open/run | Escape: return"),
      ui::label("Click a title; hover switches an open menu | Ctrl+S: save | F10: quit")),
      ui::themeSelector(themes, {{"nord", "Nord", nordTheme},
                                 {"latte", "Latte", catppuccinLatteTheme}}))
      | ui::theme(nordTheme())
      | ui::onKey("F6", [bar] { return bar.activate(); })
      | ui::onKey("Ctrl+S", save)
      | ui::onKey("F10 | Ctrl+C", quit);
  } | ui::runApp();
  // clang-format on
}
