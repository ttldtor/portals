// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/ui.hpp>
#include <portals/ui_model_find.hpp>
#include <portals/ui_style.hpp>

#include <array>
#include <string>

using namespace portals;

namespace {
struct Note {
  std::string title;
  std::string text;
  bool operator==(const Note &) const = default;
};

const std::array<ModelRow<Note>, 3> NOTES{{{{1, 1}, {"Packing checklist", "Pack the charger. Keep the charger in the cabin bag."}},
                                           {{2, 1}, {"Arrival", "The hotel has a USB charger at the reception desk."}},
                                           {{3, 1}, {"Return journey", "Check the passport before leaving for the airport."}}}};
} // namespace

/** @brief Search travel notes on a worker and display the selected note and exact match.
 * @return Standard runner status after terminal cleanup.
 */
int main() {
  ui::Ref<FindBar> find;
  ui::Ref<Label> title, before, selected, after;
  ui::Ref<ThemeSelector> themes;

  const auto show = [=](FindMatch match) {
    title.text() = "No selected note";
    before.text() = "Type a word from the notes, for example charger.";
    selected.text() = "";
    after.text() = "";
    if (!match)
      return;
    for (const auto &row : NOTES) {
      if (row.id != match.rowId())
        continue;
      title.text() = row.value.title;
      before.text() = row.value.text.substr(0, match.begin());
      selected.text() = match.text();
      after.text() = row.value.text.substr(match.end());
      break;
    }
  };

  // clang-format off
  return ui::scene(ui::vbox(
    ui::hbox(ui::label("Travel notebook"), ui::spacing(3),
      ui::button("Themes", [themes] { return themes.requestOpen(); }).fitWidth()).fitWidth(),
    ui::vbox(
      ui::label("Search all 3 notes | Literal, case-sensitive"),
      ui::findBar(find, RowCollection<Note>::from(NOTES),
        [](const Note &note) -> std::string_view { return note.text; }, "",
        {.selected = show})).framed("rounded", "Find").height(6),
    ui::vbox(
      ui::label(title, "No selected note").classes("note-title"),
      ui::hbox(ui::label(before, "Type a word from the notes, for example charger.").fitWidth(),
        ui::label(selected, "").classes("match").fitWidth(),
        ui::label(after, "").fitWidth()).fitWidth(),
      ui::spacing(1),
      ui::label("Read-only preview | Search changes neither notes nor files.")).framed("rounded", "Selected note")
      .height(7),
    ui::label("F3: next | Shift+F3: previous | Tab/Shift+Tab: controls | F10: quit"))
      .width(80).fitHeight(),
    ui::themeSelector(themes, {{"nord", "Nord", nordTheme},
                               {"latte", "Latte", catppuccinLatteTheme}}))
    | ui::theme(nordTheme())
    | ui::style(R"pss(
        .note-title { bold: true; }
        .match { bold: true; underline: true; }
        .find-bar-query { min-width: 18; }
      )pss")
    | ui::onKey(key::F3, [find] { find.next(); })
    | ui::onKey(key::SHIFT + key::F3, [find] { find.previous(); })
    | ui::onKey("F10 | Ctrl+C", ui::quit)
    | ui::runApp();
  // clang-format on
}
