// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/ui.hpp>

/** @brief Document actions with passive focus/hover hints and live theme selection.
 * @return Standard native runner status after terminal restoration.
 */
int main() {
  using namespace portals;
  using namespace std::chrono_literals;

  // clang-format off
  return [] {
    ui::Ref<Label> status;
    ui::Ref<ThemeSelector> themes;

    return ui::scene(
      ui::column(
        ui::label("Document actions"),
        ui::label("Tab moves focus | hover waits 500 ms | F10 exits"),
        ui::row(
          ui::button("Save", [status] {
            status.text() = "Document saved";
          }).tooltip("Save changes — сохранить изменения").fitWidth(),
          ui::button("Export", [status] {
            status.text() = "Portable copy exported";
          }).tooltip("Create a portable copy. The original document stays available.",
                     {.delay = 750ms, .maximumWidth = 28}).fitWidth(),
          ui::button("Themes", [themes] {
            return themes.requestOpen();
          }).tooltip("Preview Nord or Latte, then apply your choice").fitWidth()),
        ui::label(status, "Focus or hover an action to read its hint"))
        .maxWidth(70).fitHeight().framed("rounded", "Tooltips"),
      ui::themeSelector(themes, {
        {"nord", "Nord", nordTheme},
        {"latte", "Latte", catppuccinLatteTheme}}))
      | ui::onKey(key::F10, ui::quit);
  } | ui::runApp();
  // clang-format on
}
