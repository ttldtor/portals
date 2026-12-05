// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/ui.hpp>
#include <utility>

#include <expected>
#include <stop_token>
#include <string>
#include <string_view>

/** @brief Fill masked identifiers with shared state, completion rules and ordinary validation.
 * @return Runner status after terminal restoration and scene cleanup.
 */
int main() {
  using namespace portals;

  return [] {
    ui::Ref<MaskedInput> code;
    ui::Ref<MaskedInput> batch;
    ui::Ref<Label> status;
    ui::Ref<ThemeSelector> themes;

    // clang-format off
    auto scene = ui::scene([=](ManagedScene &owner) {
      const auto shared = owner.state(std::string("AB-1234"));

      return ui::vbox(
        ui::formField("Code",
          ui::maskedInput(code, "AA-9999", shared).width(16).editMode(EditMode::ON_COMPLETION),
          ui::FormFieldConfig{
            .help = "Confirm with Enter or Tab. ZZ-0000 is reserved.",
            .validateAsync = [](std::string_view value, std::stop_token stop)
              -> std::expected<FieldValidation, TreeError> {
              if (stop.stop_requested()) {
                return std::unexpected(TreeError::CLOSED);
              }

              return value == "ZZ-0000" ? FieldValidation::invalid("Reserved code; choose another")
                                       : FieldValidation::valid("Code is available");
            }}),
        ui::hbox(ui::label("Committed copy").width(18),
          ui::maskedInput("AA-9999", shared).readOnly().width(16)).fitWidth(),
        ui::formField("Batch",
          ui::maskedInput(batch, "9999-99").placeholder("1200-34").width(16)),
        ui::label(status, "Ready"),
        ui::hbox(
          ui::button("Clear draft", [code] { return code.clear(); }).fitWidth(),
          ui::button("Stage example", [code, batch] {
            code.text() = "AB-1234";
            batch.text() = "1200-34";
          }).fitWidth(),
          ui::button("Themes", [themes] { return themes.open(); }).fitWidth()).fitWidth(),
        ui::label("Paste raw or formatted values | Ctrl+Z: undo | Escape: restore"),
        ui::label("Ctrl+K, Ctrl+T: themes | F10: quit"))
        .settings({.gap = 1}).maxWidth(76).framed("rounded", "Shipment identifiers");
    }, ui::themeSelector(themes, {
      {"nord", "Nord", nordTheme},
      {"latte", "Latte", catppuccinLatteTheme}}));

    return std::move(scene)
      | ui::theme(nordTheme())
      | ui::onEditingFinished(code, [status](const EditingFinishedEvent &event) {
          if (event.outcome == EditingFinishedOutcome::PENDING) {
            status.text() = "Code check requested";

            return;
          }

          if (event.outcome == EditingFinishedOutcome::APPLIED ||
              event.outcome == EditingFinishedOutcome::UNCHANGED) {
            status.text() = "Code confirmed";

            return;
          }

          status.text() = "Complete the code or correct the rejected value";
        })
      | ui::onKey("F10 | Ctrl+C", ui::quit);
  } | ui::runApp();
  // clang-format on
}
