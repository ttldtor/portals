# User guides {#user-guides}

[Русская версия](ru/guides.md) · [Short guide](index.md) · [Documentation contents](reference-map.md) · [Glossary](glossary.md)

[Widget gallery](widget-gallery.md) — previews, examples and control guides.
These guides explain how to build an application with declarative scenes.
The table below groups them by the task you want to accomplish.

The [first application](first-application.md) develops a quick-note form in four steps.

## Guides by task

| Task | Guide |
|---|---|
| Display text with terminal images | [SIXEL and mixed scenes](sixel.md) |
| Draw measured text and shapes | [Native drawing](native-drawing.md) |
| Present frames from a background source | [FrameStream and Canvas-view](frame-stream.md) |
| Read styled text with block images | [Mixed documents](mixed-document.md) |
| Read a text document | [DocumentView](document-view.md) |
| Resolve a code-language hint | [Shared code-language catalogue](code-languages.md) |
| Edit a windowed document | [EditableDocument](editable-document.md) |
| Choose an existing file or directory | [File dialog and path picker](file-dialog.md) |
| Select one resident option | [Radio groups](radio-group.md) |
| Build an application step by step | [First application](first-application.md) |
| Compose a scene | [Declarative UI](declarative-ui.md) |
| Start the application and parse options | [Application](application.md) |
| Parse command-line arguments | [Command-line startup](cli.md) |
| Apply styles | [Styles](styling-guide.md) |
| Change the palette | [Themes](themes-guide.md) |
| Load a scene from text or a file | [Scene loading](scene-loading-guide.md) |
| Connect events and state | [Bindings and events](bindings-guide.md) |
| Add horizontal application menus | [MenuBar](menu-bar.md) |
| Bind numbers, records and live captions | [Value models](value-models.md) |
| Edit the selected model record | [Record edit sessions](record-edit.md), [typed forms](model-forms.md) |
| Arrange controls | [Layout](layout.md) |
| Place controls in cells | [Grid and overlay](grid.md) |
| Change a control through a reference | [Control references](text-property.md) |
| Keep text bookmarks through edits | [Text anchors](text-anchors.md) |
| Save navigation metadata across reopen | [Navigation checkpoints](navigation-checkpoint.md) |
| Edit a single line | [LineEdit](line-edit.md) |
| Edit a finite multiline document | [TextArea](text-area.md) |
| Enter a required text shape | [MaskedInput](masked-input.md) |
| Scan and publish source-qualified syntax roles | [Text annotations](text-annotations-guide.md) |
| Adjust a bounded numeric value | [Numeric sliders](sliders.md) |
| Enter a bounded numeric value | [Numeric editors](spin-boxes.md) |
| Choose a source row | [ComboBox and DropDown](choices.md) |
| Share commands between a menu, buttons and keys | [Menus](menus.md) |
| Validate a labeled editor | [Form fields](form-fields.md) |
| Choose a command while typing | [Indexed live suggestions](live-search.md) |
| Search a bounded document | [FindBar](find-bar.md) |
| Undo and redo edits | [Undo and redo](editor-history.md) |
| Create shared state | [Properties](property.md) |
| Supply view data | [Models](model.md) |
| Present loading, empty and error states | [Data presentation](data-presentation.md) |
| Display a large list | [Virtual lists](virtual-list.md) |
| Display a large table | [Virtual tables](virtual-table.md) |
| Compose editable controls for model records | [Virtual rows](virtual-rows.md) |
| Scroll ordinary retained content | [Scroll controls](scroll-controls.md) |
| Display a bounded plain-text log | [LogView](log-view.md) |
| Scroll virtual data | [Scrolling](scroll.md) |
| Plot values | [Charts](chart.md) |
| Handle keyboard input | [Input](input.md) |
| Report errors | [Diagnostics](diagnostics.md) |
| Wait without blocking the UI | [UI coroutines](ui-coroutines.md) |
| Integrate frame rendering | [Rendering](render.md) |
| Connect a CMake package | [Package setup](package.md) |

## Common interaction patterns

[Tooltips](tooltips.md) · [Dialogs](dialogs.md) · [Notifications](notifications.md) · [Keyboard help](key-help.md) · [Theme preview](theme-selection.md) · [Theme selector](theme-selector.md)

## Examples

[Model workspaces](model-workflows.md) connect shared selection, forms, source switching and reading places.

The [short guide](index.md) contains a complete small form.
The [click-handler example](../examples/click_handlers/main.cpp) shows state
changes and event handlers. The [gallery and dashboard](examples.md) combine
controls, models and application state. Build and run instructions are on the examples page.

## Reference and terminology

[Glossary](glossary.md) · [Documentation contents](reference-map.md) · [Current limitations](limitations.md)

[Scene and recipe reference](declarative-reference.md) describes the exact scene API.

For exact style rules, see [PSS syntax](styles.md) and [style layers](style-layers.md).
Experimental [compile-time styles](compile-time-styles.md) and
[compile-time PSS](compile-time-pss.md) have separate chapters.

## Planned capabilities

Automatic binding is **TBD — M2**; expanded PSS and theme parameters are
**TBD — M5**. See [planned features and milestones](planned-features.md) for the full list.

[Dependencies and licenses](dependencies.md).
