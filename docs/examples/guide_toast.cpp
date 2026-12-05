// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/ui.hpp>
#include <portals/ui_style.hpp>

#include <array>

using namespace portals;

/** @param light Select the light base palette and matching application accents.
 * @return A built-in theme with four explicit notification severity colors.
 */
StyleSheet notificationTheme(bool light) {
  auto sheet = light ? catppuccinLatteTheme() : nordTheme();
  const std::array colors =
    light
      ? std::array{RgbColor{30, 102, 150}, RgbColor{36, 110, 56}, RgbColor{146, 89, 0}, RgbColor{172, 48, 55}}
      : std::array{RgbColor{136, 192, 208}, RgbColor{163, 190, 140}, RgbColor{235, 203, 139}, RgbColor{255, 147, 154}};
  constexpr std::array CLASSES{"toast-info", "toast-success", "toast-warning", "toast-failure"};

  for (std::size_t i = 0; i != CLASSES.size(); ++i) {
    StyleRule rule;

    rule.selector.type = "Toast";
    rule.selector.classes.emplace_back(CLASSES[i]);
    rule.declarations.foreground = colors[i];
    sheet.rules.push_back(rule);
  }

  return sheet;
}

/** @brief Complete a packing task, undo it, and compare notification lifetimes and styles.
 * @return Standard runner status after terminal cleanup and typed diagnostics.
 */
int main() {
  // clang-format off
  return [] {
    ui::NotificationCenter notices;
    ui::Ref<ThemeSelector> themes;
    auto packed = ui::model(false);
    const auto pack = [=] {
      const auto changed = (packed.value() = true).result();
      if (!changed) {
        return;
      }

      if (!changed->changed) {
        notices.show(ui::toast("The charger is already packed.", {.duration = 2500}).warning());

        return;
      }

      notices.show(ui::toast("Charger packed. Undo is available for 4 seconds.", {.duration = 4000})
        .success().action("Undo [F8]", [packed] { packed.value() = false; }));
    };
    const auto remind = [=] {
      notices.show(ui::toast("Reminder: check your passport before departure.", {.duration = 4000}).warning());
    };
    const auto help = [=] {
      notices.show(ui::toast("Tip: keep the charging cable in your cabin bag.", {.duration = 4000}).info());
    };
    const auto send = [=] {
      notices.show(ui::toast("Offline demo: no checklist was sent. Dismiss with F9.", {.duration = std::nullopt}).error());
    };
    const auto reset = [=] {
      packed.value() = false;
      notices.clear();
    };

    return ui::scene(ui::vbox(
      ui::hbox(ui::label("Trip checklist | Delivery: offline demonstration"), ui::spacing(2),
        ui::button("Themes", [themes] { return themes.requestOpen(); }).fitWidth()).fitWidth(),
      ui::vbox(
        ui::label(packed, [](bool value) { return value ? "Charger: PACKED" : "Charger: NOT PACKED"; }),
        ui::label("Pack changes the model. Undo restores it; dismissing a message does not."))
        .height(4).framed("rounded", "Packing task"),
      ui::hbox(ui::button("Pack [F2]", pack), ui::button("Reminder [F3]", remind),
        ui::button("Tip [F4]", help), ui::button("Send [F5]", send), ui::button("Reset [F6]", reset)).fitWidth(),
      ui::notifications(notices,
        ui::vbox(ui::label("Messages appear here without taking keyboard focus."), ui::spacing(9))
          .height(12).framed("rounded", "Notifications"),
        {.maxVisible = 4, .maximumWidth = 70, .textResolver = {}}),
      ui::label("F8: Undo | F9: dismiss latest | Tab/Shift+Tab: controls | F10: quit"),
      ui::label("No network requests or file writes. Reset clears messages and the task."))
        .maxWidth(82).fitHeight(),
      ui::themeSelector(themes, {{"nord", "Nord", [] { return notificationTheme(false); }},
                                 {"latte", "Latte", [] { return notificationTheme(true); }}}))
      | ui::theme(notificationTheme(false))
      | ui::style("Toast.toast-action { bold: true; underline: true; } Toast.toast-dismiss { bold: true; }")
      | ui::onKey("F2", pack)
      | ui::onKey("F3", remind)
      | ui::onKey("F4", help)
      | ui::onKey("F5", send)
      | ui::onKey("F6", reset)
      | ui::onKey("F8", [notices] { notices.activateLatest(); })
      | ui::onKey("F9", [notices] { notices.dismissLatest(); })
      | ui::onKey("F10 | Ctrl+C", ui::quit);
  } | ui::runApp();
  // clang-format on
}
