# Horizontal application menus {#menu-bar}

[Русская версия](ru/menu-bar.md) · [Shared actions](actions.md) · [Popup menus](menus.md)

Use `ui::menuBar` for a horizontal row of application menus. Each group uses
the existing `ui::submenu` declaration; its leaves refer to shared actions.
The bar opens one `PopupMenu`, including nested submenus. A button or explicit
shortcut can invoke the same action and observe the same availability, caption and callback.

## A complete application

Build `portals_docs_menu_bar` with tests enabled, then run it in a terminal.
For an installed SDK, compile this [complete source](examples/guide_menu_bar.cpp)
and link `portals::core`; see [package setup](package.md).

\include guide_menu_bar.cpp

F6 activates the row. Left/Right move between eligible displayed headings and
the overflow heading; Home/End select its first/last eligible heading.
Down, Enter or Space opens the selection. Escape returns focus to the control
that was active before the menu session. Clicking a heading opens it directly.
There is no implicit global activation key: the example binds F6 explicitly.
F10 remains the application's quit binding.

Tab can focus the row without starting a menu session. On a focused row, the
first local navigation, open or mnemonic key starts that session after ordinary
application shortcuts have had priority. Its previous focus is then the row
itself: Escape returns to the row, and another Tab continues normal traversal.
This differs from F6 activation while an editor is focused, which returns to
that editor. Escape on an inactive row does not open a menu.

While a dropdown owns the modal input scope, ordinary application shortcuts,
including F10 and Ctrl+S in this example, follow the existing modal suppression.
Close the menu first. The action's shortcut caption is presentation metadata;
it does not install a key binding.

## A larger example and two themes

Build `portals_docs_menu_bar_full` for [the complete application](../examples/menu_bar/main.cpp).
It adds Export / Format, localized headings, a theme selector and the same Save
action on a button. The linked source contains the whole client, including setup and shutdown. It writes no files.

![Application menus in Nord](images/menu-bar-nord.gif)

![Application menus in Latte](images/menu-bar-latte.gif)

Images are rasterized from the native example's captured VT cells. Font rendering
and GIF pacing are illustrative; physical terminal pixels and presentation FPS
were not measured.

Resize the terminal to see the overflow heading. With a dropdown open, moving
the pointer onto another eligible displayed heading switches menus. Hovering
an inactive bar does not open it or take focus. Hosts that do not report
unbuttoned pointer motion still support clicking and keyboard navigation.
Use `MenuBarOptions::switchOnHover = false` to disable hover switching.

## Overflow and navigation

The row never wraps. Layout keeps a fitting prefix of whole headings and an
overflow heading when needed. The overflow popup lists the omitted groups;
their existing submenus reach all the commands.

![Omitted groups in a narrow window](images/menu-bar-overflow.png) A long first heading can put
every group into overflow. A one-cell-wide row uses `>` when the configured
overflow caption cannot fit. A zero-width or zero-height widget cannot provide
a pointer target; opening without valid arranged anchor geometry is rejected.

Header and popup text follows the scene's Unicode width policy. Painting does
not split a grapheme to create a hit target. Resizing remaps the current source
group and submenu path to the new layout, or uses an eligible fallback when a
group is no longer available. Hidden groups occupy neither a heading nor an
overflow row. A visible group without an eligible command remains disabled.

While the row is armed, a unique explicit heading mnemonic opens its group;
duplicate mnemonics cycle matching eligible headings. Inside a popup, the
existing active-panel mnemonic rules apply. Captions keep literal `&` characters.
ASCII matching ignores case; other Unicode scalars compare exactly, without
locale-dependent folding. No bare-Alt or global Alt-letter binding is installed.

At a root popup, Left switches to the preceding heading. Right opens the selected
submenu when possible, otherwise switches to the next heading. In deeper panels,
Left and Escape close one level and Right keeps the existing submenu behavior.
Escape at the root ends the whole bar session. Tab and Shift+Tab end the session
and resume ordinary focus traversal once. Clicking the same open heading ends
the session; clicking outside closes the menu and consumes that press.

Reported key press activates; explicit repeat/release does not execute or open
another menu. Navigation may repeat. Terminals that report held keys as repeated
presses retain that reported behavior; the bar does not infer a debounce interval.
Opening or switching menus never bypasses another modal dialog's input scope.

## Configure a finite menu

`MenuBarOptions` provides the following settings:

| Field | Default | Meaning |
| --- | --- | --- |
| `maxGroups` | 32 | Maximum number of structural top-level groups. |
| `maxHeaderBytes` | 8192 | Aggregate header and overflow-caption UTF-8 byte budget. |
| `headerPadding` | 1 | Cells on each side of a complete header. |
| `headerGap` | 0 | Cells between displayed headers. |
| `overflowText` | `>` | Overflow caption; tiny widths use a one-cell fallback. |
| `switchOnHover` | `true` | Pointer motion switches an already-open menu. |
| `popup` | `PopupMenuOptions{}` | Existing popup bounds and presentation. |

`popup` defaults to 256 total source entries, depth 8, a 60×20 panel cap and a
one-cell panel gap. Source top-level groups count
in the entry/depth limits; the overflow projection does not add another source
entry or presenter. Limits must be positive; padding and gap are nonnegative.

Pass options to `ui::menuBar(bar, groups, options)`. The span and initializer-list
overloads copy finite groups; caller storage need not survive the factory call.
Top-level entries must be structural `ui::submenu` groups. The group structure
is immutable after mounting. Changing a caption, checked state, availability or visibility, rebinding or retiring
a shared action uses the existing ActionSet API and updates its presenters.

## Styling and sizing {#menu-bar-styling-reference}

The default size policy is flexible width and a natural one-row height.
Ordinary size modifiers remain available. Styles use `MenuBar`, `Control` and
the `menu-bar` class. Header states use normal, focused/active and disabled
styles. The companion retains `PopupMenu` / `Menu` styling; changing the palette
does not create another action set or change command identity.

## References, errors and lifetime

`ui::Ref<MenuBar>` observes the real retained control. A new `activate()` session
arms the row and selects its first eligible displayed heading. An already-active
activation is unchanged and does not replace the saved focus.
`open(originalGroupIndex)` opens an eligible source group, including one reached
through overflow. Hidden, disabled or out-of-range groups are rejected.
`dismiss()` ends the session; an inactive session is unchanged. `opened()` and
`activated()` are checked observations, not command invocations.

For retained-widget inspection, `MenuBar::selectedIndex()` reports the original
group ordinal, or no value for overflow or no selection.
`overflowedGroupCount()` counts visible groups represented by overflow.

Commands use the existing checked Ref and report-once error path. Construction,
admission, geometry and callback failures retain typed causes. A retired or
foreign-session reference does not silently select another bar. Code running on
another thread must use the existing application handoff rather than operating
on the Ref directly.

The scene owns one private popup companion and its input scope. Removing the bar
retires the companion. A leaf closes the popup and returns from the bar scope
before invoking its shared action once. Failed focus return prevents invocation.
Callbacks may remove the action, bar or scene; no borrowed widget is retained
for continuation after the action. Mount failure rolls back unpublished nodes,
action presenters and references through the existing scene transaction.

## Load the presentation from a resource

Register the code-owned action graph with `SceneResourceOptions::menuBar`.
Resources describe sizing, classes, visibility and enabled state, not executable
callbacks or key bindings. Registry captures retain cold action declarations until
the scene attaches them. The real recipe preserves its automatic overlay-host
requirement, including when nested in a loaded container.

\include guide_menu_bar_resource.cpp

Build `portals_docs_menu_bar_resource`; the [complete source](examples/guide_menu_bar_resource.cpp)
uses the same Ref and keyboard API as the ordinary client. A named lookup such
as `scene.get<MenuBar>("main-menu")` observes the same widget. Registration and
loader errors follow [scene loading](scene-loading-guide.md), before terminal entry.
