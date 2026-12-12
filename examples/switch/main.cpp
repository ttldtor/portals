// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/ui.hpp>
#include <portals/ui_style.hpp>

/** @brief Demonstrate model-backed switches and concise programmatic property assignments.
 * @return Standard native runner status after terminal restoration and typed reporting.
 */
int main() {
  using namespace portals;
  ui::Ref<Switch> network;
  ui::Ref<Switch> policy;
  ui::Ref<Label> summary;
  ui::Ref<ThemeSelector> themes;
  auto changes = std::make_shared<unsigned>(0);

  // clang-format off
  auto scene = ui::scene([=](ManagedScene &owner) {
    return ui::vbox(
      ui::hbox(LinearOptions{.gap = 2, .padding = {}}, ui::button("Themes", [themes] { return themes.requestOpen(); }),
        ui::label("Device settings | F10: quit")),
      ui::label("Space, Enter or a click toggles the focused switch."),
      ui::vbox(
        ui::toggle(network, "Network", owner.state(true)).id("network").classes({"settings"}).fitWidth(),
        ui::toggle("Notifications", false).fitWidth())
        .framed("rounded", "Apply immediately"),
      ui::vbox(
        ui::toggle(policy, "Managed updates (read-only)", true).settings({.readOnly = true}).fitWidth(),
        ui::toggle("Unavailable device", false).enabled(false).fitWidth())
        .framed("rounded", "Managed settings"),
      ui::hbox(LinearOptions{.gap = 2, .padding = {}},
        ui::button("Turn network on").onClick([network] { network.checked() = true; }),
        ui::button("Turn network off").onClick([network] { network.checked() = false; }),
        ui::button("Apply managed update").onClick([policy] { policy.checked() = false; })),
      ui::label(summary, "Network user changes: 0"),
      ui::label("Buttons also update read-only values without a user change event."))
      .maxWidth(76).fitHeight();
  }, ui::themeSelector(themes, {
    {"nord", "Nord", nordTheme},
    {"latte", "Latte", catppuccinLatteTheme}}));

  return scene
    | ui::onChange(network, [summary, changes](bool on) {
        summary.text() = text("Last network change: {} | Network user changes: {}", on ? "on" : "off", ++*changes);
      })
    | ui::theme(nordTheme())
    | ui::onKey("F10 | Ctrl+C", ui::quit)
    | ui::runApp();
  // clang-format on
}
