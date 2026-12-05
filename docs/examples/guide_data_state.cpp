// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/ui.hpp>
#include <portals/ui_style.hpp>

/** @brief Present package-search outcomes and an explicit retry without performing network I/O.
 * @return Standard runner status after diagnostics and terminal restoration.
 */
int main() {
  using namespace portals;

  // clang-format off
  return [] {
    ui::Ref<DataStateView> presentation;
    ui::Ref<ThemeSelector> themes;
    DataStateConfig config;

    config.contentPolicy = DataContentPolicy::REPLACE;
    config.labels.loading = TextValue{"Searching packages..."};
    config.labels.empty = TextValue{"No packages match this query."};
    config.labels.error = TextValue{"Package search failed."};
    config.labels.offline = TextValue{"Package service is offline."};
    config.labels.refreshing = TextValue{"Refreshing package versions..."};
    config.retry = [presentation] {
      return presentation.display({DataPhase::LOADING});
    };

    return ui::scene(ui::vbox(
      ui::hbox(LinearOptions{.gap = 2, .padding = {}},
        ui::button("Themes", [themes] { return themes.requestOpen(); }),
        ui::label("Package search | F10: quit")),
      ui::label("Query: terminal UI"),
      ui::dataStateView(DataPresentation{DataPhase::READY},
        ui::vbox(
          ui::label("NAME                  VERSION   DESCRIPTION"),
          ui::label("portals               0.1       Terminal UI controls"),
          ui::label("terminal-tools        1.4       Terminal utilities")), config)
        .reference(presentation).height(7).framed("rounded", "Search results"),
      ui::hbox(
        ui::button("Search", [presentation] {
          return presentation.display({DataPhase::LOADING});
        }),
        ui::button("Results", [presentation] {
          return presentation.display({DataPhase::READY});
        }),
        ui::button("No matches", [presentation] {
          return presentation.display({DataPhase::EMPTY});
        })),
      ui::hbox(
        ui::button("Network error", [presentation] {
          return presentation.display({DataPhase::FAILED});
        }),
        ui::button("Offline", [presentation] {
          return presentation.display({DataPhase::OFFLINE});
        }),
        ui::button("Refresh", [presentation] {
          return presentation.display({DataPhase::REFRESHING});
        })),
      ui::label("Demo outcomes: buttons simulate a request; no network access."),
      ui::label("Refresh keeps the last results; Retry starts a new search."))
        .maxWidth(72),
      ui::themeSelector(themes, {
        {"nord", "Nord", nordTheme},
        {"latte", "Latte", catppuccinLatteTheme}}))
      | ui::theme(nordTheme())
      | ui::onKey("F10 | Ctrl+C", ui::quit);
  } | ui::runApp();
  // clang-format on
}
