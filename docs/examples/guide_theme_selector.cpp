// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/ui.hpp>

/** @brief Request a theme chooser after editing callbacks change the main form.
 * @return Standard runner status after terminal cleanup and final diagnostics.
 */
int main() {
  using namespace portals;

  // clang-format off
  return [] {
    ui::Ref<LineEdit> input;
    ui::Ref<Label> status;
    ui::Ref<ThemeSelector> selector;

    return ui::scene(
      ui::column(
        ui::label("Edit the value, then click Themes."),
        ui::lineEdit(input, "Example value").editMode(EditMode::ON_COMPLETION).width(28),
        ui::label(status, "Waiting for edit completion"),
        ui::button("Themes", [selector] {
          return selector.requestOpen();
        }).fitWidth(),
        ui::label("Ctrl+K, Ctrl+T opens Themes | F10 exits"))
        .maxWidth(76).fitHeight().framed("rounded", "Theme requests"),
      ui::themeSelector(selector, {
        {"nord", "Nord", nordTheme},
        {"latte", "Latte", catppuccinLatteTheme}}))
      | ui::onEditingFinished(input, [status](const EditingFinishedEvent &) {
          status.text() = "Edit completion received";
        })
      | ui::onKey("F10", ui::quit);
  } | ui::runApp();
  // clang-format on
}
