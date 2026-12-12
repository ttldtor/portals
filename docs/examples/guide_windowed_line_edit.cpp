// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/ui.hpp>

#include <expected>
#include <format>
#include <iostream>
#include <memory>
#include <new>
#include <string>
#include <string_view>
#include <utility>

/** @brief Edit one bounded text window and return to each model's reading position.
 * @return Runner status, or one if application setup cannot be admitted.
 */
int main() {
  using namespace portals;

  try {
    auto budget = SourceBudget::create();

    if (!budget) {
      std::cerr << "Cannot reserve the editor budget\n";

      return 1;
    }

    const auto makeDocument = [budget = *budget](std::string title) {
      for (unsigned item = 1; item <= 128; ++item) {
        title += std::format(" | item {:03}", item);
      }

      auto bytes = std::make_shared<const std::string>(std::move(title));
      auto source = std::make_shared<MemoryDocumentProvider>(std::move(bytes));

      return EditableDocument::create(std::move(source), budget);
    };

    auto first = makeDocument("First document");
    auto second = makeDocument("Second document");

    if (!first || !second) {
      std::cerr << "Cannot create the document models\n";

      return 1;
    }

    return [first = *first, second = *second] {
      ui::Ref<WindowedLineEdit> input;
      ui::Ref<Label> status;
      ui::Ref<Label> active;
      ui::Ref<ThemeSelector> themes;
      ui::WindowedLineEditConfig config;

      config.options.maxWindowBytes = 256;

      config.result = [input, status](const WindowedLineEditResult &result) -> std::expected<void, TreeError> {
        if (auto state = input.status()) {
          const auto outcome =
            result.error ? (result.receipt ? "edit accepted; refresh failed" : "command refused") : "ready";

          status.text() =
            std::format("Byte {} | {} | {}", state->selection.cursor, state->dirty ? "modified" : "unchanged", outcome);
        }

        return {};
      };

      const auto choose = [input, status, active](const std::shared_ptr<EditableDocument> &model,
                                                  std::string_view name) {
        if (auto switched = input.setModel(model)) {
          active.text() = std::string(name);

          if (auto current = input.status()) {
            status.text() = current->preparing ? "Preparing" : "Ready";
          } else {
            status.text() = "Editor unavailable";
          }
        } else {
          status.text() = "Model switch refused; finish pending input and try again";
        }
      };
      const auto chooseFirst = [choose, first] {
        choose(first, "First document");
      };
      const auto chooseSecond = [choose, second] {
        choose(second, "Second document");
      };

      // clang-format off
      return ui::scene(
        ui::column(
          ui::label("Windowed line editing | F2/F3: model | F10: quit"),
          ui::row(
            ui::button("First [F2]", chooseFirst),
            ui::button("Second [F3]", chooseSecond),
            ui::button("Themes", [themes] { return themes.requestOpen(); })),
          ui::label(active, "First document"),
          ui::windowedLineEdit(input, first, std::move(config)),
          ui::label(status, "Preparing"),
          ui::label("Tab: focus | arrows/Home/End: move | Shift: select | Ctrl+Z/Y: history")),
        ui::themeSelector(themes, {
          {"nord", "Nord", nordTheme},
          {"latte", "Latte", catppuccinLatteTheme}}))
        | ui::onKey("F2", chooseFirst)
        | ui::onKey("F3", chooseSecond)
        | ui::onKey("F10", ui::quit);
      // clang-format on
    } | ui::runApp();
  } catch (const std::bad_alloc &) {
    std::cerr << "Cannot allocate the editor application\n";

    return 1;
  }
}
