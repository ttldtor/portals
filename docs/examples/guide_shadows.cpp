// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/ui.hpp>
#include <portals/ui_style.hpp>

/** @brief Preview independent shadows on ordinary controls and popup panels.
 * @return Application status after terminal cleanup.
 */
int main() {
  using namespace portals;

  ui::Ref<Label> preview, status;
  ui::Ref<Button> file;
  ui::Ref<PopupMenu> commands;
  ui::Ref<ThemeSelector> themes;
  ui::ActionSet actions;
  auto save = actions.action("save", "Save", [status] {
    status.text() = "Preview saved";
  });
  auto copy = actions.action("copy", "Save a copy", [status] {
    status.text() = "Copy selected";
  });

  // clang-format off
  return ui::scene(
    ui::vbox(
      ui::label("Document desk | shadows follow the control, not its frame"),
      ui::hbox(
        ui::button(file, "File", [=] { commands.open(file); }).fitWidth(),
        ui::spacing(3),
        ui::button("Themes", [themes] { return themes.requestOpen(); }).fitWidth()).fitWidth().height(3),
      ui::hbox(
        ui::label(preview, "A note without a frame").width(28).height(4),
        ui::spacing(5),
        ui::vbox(
          ui::label("Quarterly report"),
          ui::label("Revenue  125,000"),
          ui::label("Profit    43,000"))
          .framed("rounded", "Document").width(30).height(5)).height(7),
      ui::label(status, "Open File > Export. Overlay keeps text; solid covers it."),
      ui::label("F2: File | F10: quit")),
    ui::popupMenu(commands, {
      ui::menuItem(save, U's'),
      ui::submenu("Export", {ui::menuItem(copy, U'c')}, U'e')
    }),
    ui::themeSelector(themes, {
      {"nord", "Nord", nordTheme},
      {"latte", "Latte", catppuccinLatteTheme}}))
    | ui::theme(nordTheme())
    | ui::shadow(file)
    | ui::shadow(preview)
    | ui::shadow(commands)
    | ui::style("Border { shadow: solid; }")
    | ui::onKey(key::F2, [=] { commands.open(file); })
    | ui::onKey("F10 | Ctrl+C", ui::quit)
    | ui::runApp();
  // clang-format on
}
