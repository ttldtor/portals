// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/ui.hpp>
#include <utility>

/** @brief Enter a required masked code; only complete values reach the committed source.
 * @return Runner status after terminal restoration and scene cleanup.
 */
int main() {
  using namespace portals;
  return [] {
    ui::Ref<MaskedInput> code;
    ui::Ref<Label> accepted;
    auto scene = ui::scene(ui::vbox(ui::maskedInput(code, "AA-9999").placeholder("AB-1234"),
                                    ui::label(accepted, "Waiting for a complete code"), ui::label("F10 quits")));

    return std::move(scene) |
           ui::onTextEdited(code,
                            [accepted](const TextEditedEvent &event) {
                              if (event.result.commit) {
                                accepted.text() = event.result.commit->snapshot->value;
                              }
                            }) |
           ui::onKey(key::F10, ui::quit);
  } | ui::runApp();
}
