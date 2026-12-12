// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/ui.hpp>
#include <portals/ui_style.hpp>

#include <format>

/** @brief Manually track one work item; the gauge owns its current fractional value. */
int main() {
  using namespace portals;
  constexpr double STEP = .125;
  ui::Ref<Gauge> progress;
  ui::Ref<FormField> workItem;
  ui::Ref<Label> status;
  ui::Ref<LogView> history;
  ui::Ref<ThemeSelector> themes;
  ui::FormFieldConfig workItemConfig;

  workItemConfig.help = "Name the work you are tracking manually";

  auto record = [=](std::expected<void, ManagedError> changed, std::string_view action) {
    if (changed) {
      status.text() = workItem.text() + text(" · {}", action);
      history.append(std::format("{}\n", action));
    }

    return changed;
  };

  // clang-format off
  auto scene = ui::scene(ui::vbox(
    ui::hbox(LinearOptions{.gap = 2, .padding = {}},
      ui::button("Themes", [themes] { return themes.requestOpen(); }),
      ui::label("Progress workbench | F10: quit")),
    ui::formField(workItem, "Work item", "Review the change", workItemConfig),
    ui::vbox(ui::label("Completed amount"), ui::gauge(progress, .25).width(40))
      .framed("rounded", "Progress display"),
    ui::label("Each step is one eighth; exceeding 0..1 reports an error and ends this run"),
    ui::hbox(
      ui::button("Advance 1/8").onClick([=] {
        return record(progress.adjust(STEP), "Advanced by one eighth");
      }),
      ui::button("Back 1/8").onClick([=] {
        return record(progress.adjust(-STEP), "Moved back by one eighth");
      }),
      ui::button("Reset").onClick([=] {
        return record(progress.value(0), "Reset to zero");
      }),
      ui::button("Complete").onClick([=] {
        return record(progress.value(1), "Marked complete");
      })),
    ui::label(status, "Started at one quarter"),
    ui::logView(history, "Started at one quarter\n", {.limits = {.maxLines = 32}})
      .height(5).framed("rounded", "Action history")).maxWidth(88),
    ui::themeSelector(themes, {
      {"nord", "Nord", nordTheme},
      {"latte", "Latte", catppuccinLatteTheme}}));

  return scene
    | ui::theme(nordTheme())
    | ui::onKey("F10 | Ctrl+C", ui::quit)
    | ui::runApp();
  // clang-format on
}
