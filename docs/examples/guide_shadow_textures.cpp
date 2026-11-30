// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/ui.hpp>
#include <portals/ui_style.hpp>

/** @param name Visible preset name and selector ID.
 * @return Fixed-size card with room for its independently painted shadow.
 */
auto card(std::string_view name) {
  using namespace portals;

  return ui::vbox(ui::border(ui::vbox(ui::label(name), ui::label("Shared prepared tile")))
                    .id(name)
                    .classes("texture")
                    .width(25)
                    .height(4),
                  ui::spacing(2))
    .width(27)
    .height(6);
}

/** @brief Compare built-in and custom textures, with live theme selection.
 * @return Runner status after terminal cleanup.
 */
int main() {
  using namespace portals;

  ui::Ref<ThemeSelector> themes;

  // clang-format off
  return ui::scene(ui::vbox(
    ui::label("Shadow textures | Unicode + portable ASCII"),
    ui::hbox(
      ui::button("Themes", [themes] { return themes.open(); }).fitWidth(),
      ui::spacing(3), ui::label("Tab: focus | Enter: theme | F10: quit"))
      .fitWidth().height(3),
    ui::grid(card("light"), card("medium"), card("dense"),
             card("dots"), card("checkerboard"), card("slash"),
             card("backslash"), card("custom"), card("ascii"))
      .columns(3).columnGap(1).fitWidth().fitHeight(),
    ui::label("Spaces in a tile are holes: the surface underneath stays visible.")),
    ui::themeSelector(themes, {{"nord", "Nord", nordTheme},
                               {"latte", "Latte", catppuccinLatteTheme}}))
    | ui::theme(nordTheme())
    | ui::style(R"pss(
        .texture { shadow: solid; shadow-color: #697783; shadow-offset-x: 2; shadow-offset-y: 1; }
        #light { shadow-texture: light; }
        #medium { shadow-texture: medium; }
        #dense { shadow-texture: dense; }
        #dots { shadow-texture: dots; }
        #checkerboard { shadow-texture: checkerboard; }
        #slash { shadow-texture: slash; }
        #backslash { shadow-texture: backslash; }
        #custom { shadow-texture: "╱ ", " ╲" / "/ ", " \\"; }
        #ascii { glyph-profile: ascii; shadow-texture: "╱ ", " ╲" / "/ ", " \\"; }
      )pss")
    | ui::onKey("F10 | Ctrl+C", ui::quit)
    | ui::runApp();
  // clang-format on
}
