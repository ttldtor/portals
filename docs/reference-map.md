# Documentation contents {#reference-map}

[Русская версия](ru/reference-map.md) · [Short guide](index.md) · [Task guides](guides.md) · [Glossary](glossary.md)

[Widget gallery](widget-gallery.md) — previews, examples and control guides.

[Text and SIXEL graphics](sixel.md) — optional renderer, terminal geometry and a complete illustrated page.
[FrameStream and Canvas-view](frame-stream.md) — bounded frame delivery, background preparation and source/presentation outcomes.
[Mixed documents](mixed-document.md) — bounded styled source fragments, typed text/image anchors and worker-prepared viewports.
Follow the [first application](first-application.md) to build a note form in four
steps. For a particular change, choose a [task guide](guides.md). The sections
below collect the detailed guides and API contracts.

## Start here

[Short guide](index.md) · [First application](first-application.md) · [Task guides](guides.md) · [Glossary](glossary.md)

[Runnable examples](examples.md), [frames, gauges and sizing](compact-primitives.md),
and the [editor history example](editor-history-demo.md) provide complete programs.
[Text formatting and columns](compact-examples.md) explains the shorter text and table API.
[Package setup](package.md) covers SDK installation and toolchain compatibility;
[building Portals and its examples](getting-started.md) is for working with the library sources.
Read [current limitations](limitations.md) for qualified platforms and runtime boundaries.

## Application API

- [Declarative composition](declarative-ui.md), [scene and recipe reference](declarative-reference.md), [application runner](application.md), [managed controls](managed-controls.md).
- [Command-line startup](cli.md): parse arguments before opening the terminal and read process snapshots.
- [Bindings and events](bindings-guide.md), [value models](value-models.md), [properties](property.md), [control references](text-property.md).
- [Input](input.md), [focus and routing](focus.md), [diagnostics](diagnostics.md).
- [Scene loading](scene-loading-guide.md).

## Styles and themes

[Styling guide](styling-guide.md) · [Themes guide](themes-guide.md) · [PSS syntax](styles.md) · [Style layers](style-layers.md)

Use style layers when palette changes must preserve application and user overrides.

## Controls and data

- [Masked input](masked-input.md): required Unicode slots, shared draft/history and field validation.
- [TextArea](text-area.md): finite multiline editing, independent views and shared Undo.
- [Text annotation design](text-annotations.md): shared source, role and publication boundaries.
- [Text annotation guide](text-annotations-guide.md): finite scanning, owning results and checked publication.

- [Model workspaces](model-workflows.md): complete list/table/form, log and document applications.

- [Basic controls](controls.md), [LineEdit](line-edit.md), [text history](text-history.md), [editor undo and redo](editor-history.md).
- [Numeric editors](spin-boxes.md): numeric drafts, confirmation modes and step buttons.
- [Layout](layout.md), [grid and overlay](grid.md), [scrolling](scroll.md), [charts](chart.md).
- [Immutable models](model.md), [bounded queries](model-queries.md), [layout-driven view preparation](virtual-preparation.md).
- [Data presentation](data-presentation.md) describes loading, empty, error and offline states around content.
- [Indexed live suggestions](live-search.md), [field validation](form-fields.md), [current-record forms](model-forms.md).
- [Model-backed choices](choices.md): ComboBox and DropDown.
- [Menus](menus.md): shared commands with keyboard and mouse selection.
- [MenuBar](menu-bar.md): horizontal application menus, overflow and shared actions.
- [Virtual lists](virtual-list.md), [virtual tables](virtual-table.md), [interactive virtual rows](virtual-rows.md).
- [Retained-content scrolling](scroll-controls.md), [virtual-data scrolling](scroll.md).
- [Tooltips](tooltips.md), [Dialogs](dialogs.md), [notifications](notifications.md), [keyboard help](key-help.md).
- [Theme preview](theme-selection.md), [theme selector](theme-selector.md).
- [UI coroutines](ui-coroutines.md), [scheduler](scheduler.md).

## Library internals

- [Architecture and event-flow diagrams](architecture.md), [widget ownership](widget-tree.md), [geometry](geometry.md).
- [Planned multiline editor contracts](editor-contracts.md): document/view ownership, shared history, language-provider boundaries and the initial syntax-engine decision; no implemented editor API.
- [UTF-8 and cell width](text.md), [cell buffer](cell-buffer.md), [rendering](render.md), [frame diff and output](diff.md).
- [Terminal session](terminal.md), [terminal probe and observed capabilities](terminal-probe.md).
- [Legacy compatibility](legacy.md): the supported path for the existing streaming MarketDepthModelSample.

## API reference

In generated HTML, @ref fluent_ui "Declarative UI headers" groups references,
recipes, lifecycle and resource extensions by responsibility.

In generated HTML, use **API reference** to find types, concepts, namespaces,
members and headers. For example, [ui::Scene](../include/portals/ui_scene.hpp)
and [WidgetTree](../include/portals/widget.hpp) link to type contracts in HTML
and to their public headers in the repository. Ordinary application code starts
with `ui.hpp`, `managed.hpp` and `application.hpp`.

Experimental alternatives have separate contracts:
[compile-time scenes](compile-time-scenes.md), [typed compile-time styles](compile-time-styles.md)
and [compile-time PSS](compile-time-pss.md). Applications can use declarative
composition and runtime PSS without these alternatives.

## Plans and development

[Planned features and milestones](planned-features.md)

- [Contributor guide](development.md), [developer tools](developer-tools.md), [testing](testing.md), [fuzzing](../fuzz/README.md).
- [Managed API measurements](managed-performance.md): reproducible costs and known scaling limits. Results describe the measured workloads.
- [API design scenarios](api-design.md): exploratory material; check current contracts before using a proposal.
- [Releasing](releasing.md), [release notes](../ReleaseNotes.md), [dependencies and licenses](dependencies.md).
- Dependency provenance: [utf8proc](../vendor/utf8proc/README.md), [Textual palette attribution](../vendor/textual/README.md), [test-only doctest](../vendor/doctest/README.md).

## Reading on GitHub and as HTML

Relative Markdown links work in a checkout and on GitHub. Complete example
sections link to real source files. Doxygen `\include` commands expand into
numbered listings in HTML; on GitHub, use the accompanying source link. Labels
such as `{#examples}` are Doxygen identifiers.

Markdown describes the selected source branch. The [published HTML](https://ttldtor.github.io/portals/)
follows the latest stable release; PR checks provide a preview artifact.
HTML adds structured navigation, search and API links to these same guides.
Its generated directory also works offline. Language links at the top of each
translated page lead to the same topic. Links marked **English** lead to material
that has no Russian translation yet. See [translation maintenance](development.md#documentation-translations)
for source revisions and update rules.

## Experimental browser host

[WASM Gallery and Level](wasm-gallery.md): build, host tools, input, lifecycle and device qualification limits.

- [Text anchors, document selection and savepoints](text-anchors.md).
- [Portable navigation metadata and provider codecs](navigation-checkpoint.md).

- [RGB resources and Canvas image commands](raster-resources.md).
