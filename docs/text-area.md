# Multiline editing — TextArea {#text-area}

[Русская версия](ru/text-area.md) · [LineEdit](line-edit.md) · [Text anchors](text-anchors.md)

`ui::textArea("First line\nSecond line")` creates a finite UTF-8 editor. Enter
inserts a newline. A view keeps its own caret, selection and viewport; several
views can edit one `FiniteTextDocument` and share its Undo history.

## Complete application

\include guide_text_area.cpp

Build target `portals_text_area_example` with `PORTALS_BUILD_TESTS` or
`PORTALS_BUILD_EXAMPLES` enabled. Run it without arguments; `--help` prints the
controls, limits and exit statuses without opening a terminal session. The
example does not read or write files. Its clipboard is application-local: it
does not replace the operating-system clipboard. Terminal bracketed paste is
also accepted. Themes selects Nord or Latte; F10 requests orderly shutdown.

The source is complete, including document admission, the clipboard service,
allocation handling and terminal cleanup through `ui::runApp()`.

![TextArea in the Nord theme](images/text-area-dark.gif)

![TextArea in the Latte theme](images/text-area-light.gif)

Illustrative rasterizations of native replay terminal cells, not physical
terminal recordings. Glyph coverage depends on the terminal font.

## Document and view ownership

The no-model overload creates an owning finite document at mount:

```cpp
ui::Ref<TextArea> notes;
auto recipe = ui::textArea(notes, "Draft\n").framed("rounded", "Notes").height(8);
```

An explicit `std::shared_ptr<portals::FiniteTextDocument>` creates a view of that document.
Closing a view releases its attachment and presentation; another owner can keep
the document and history alive. Attached positions are scalar metadata held by
the view, with weak registrations in the document. They retain no widget or UI
callback. Every accepted edit maps all live attachments before publication,
including hidden views that have not prepared another frame.

Undo or Redo from any writable view changes the shared document. It restores
the original initiating view's saved selection if that same attachment is still
alive. Other views map their own positions. It does not move focus or restore
another view's scroll geometry. Edits from different views cannot join one
typing group, and a rejected edit does not split a previously accepted group.

TextArea edits its document directly. It has no separate Property draft,
validation/commit mode or Escape-to-revert behavior. Application publication,
file import/export and large source-backed editing are separate capabilities.
The scene-bound `ui::FiniteTextDocument` publishing facade from Text anchors
is a separate adapter; this overload takes the UI-independent core document.
The broader [planned editor contract](editor-contracts.md) remains a plan for
those stages; this finite slice does not implement every item on that page.

## Input and coordinates

| Input | Behavior |
| --- | --- |
| Enter | Insert the configured LF, CRLF or CR separator; default LF. |
| Tab / Shift+Tab | Traverse focus using the existing router. |
| Ctrl+Tab | Insert one literal U+0009 tab when the host reports that chord. |
| Left / Right | Move by a complete extended grapheme cluster. |
| Up / Down / PgUp / PgDn | Move by logical rows, retaining the preferred terminal-cell column. |
| Home / End | Move to the logical line's source boundaries. |
| Ctrl+Home / Ctrl+End | Move to the document boundaries. |
| Shift + navigation | Extend selection from its fixed anchor. |
| Ctrl+A | Select all source bytes at valid grapheme boundaries. |
| Backspace / Delete | Remove the selection or one complete neighboring grapheme. |
| Ctrl+Z / Ctrl+Y / Ctrl+Shift+Z | Traverse the document's shared history. |
| Ctrl+C / Ctrl+X / Ctrl+V | Use the supplied `Clipboard` service. |
| Wheel | Scroll one logical row per normalized detent; fractional input accumulates. |
| Left click / Shift+click | Place or extend selection at a checked grapheme boundary. |

Source bytes are preserved without Unicode or newline normalization. LF, CRLF,
lone CR, U+2028 and U+2029 form logical line breaks. CRLF is not split by editing.
A terminal separator leaves a real final empty logical line. Tabs remain tabs
in source and use configurable logical-line tab stops, four cells by default.
Other unsupported/control graphemes render safely without emitting their raw
terminal control bytes. A partially clipped wide glyph is not drawn as half a
glyph.

This slice uses unwrapped logical lines and independent horizontal/vertical
scrolling. Vertical scrolling clamps to the last full page. Byte offsets,
grapheme boundaries, logical rows and terminal-cell columns are distinct units.
`TextAreaStatus::firstVisibleLine` is zero-based; its selection endpoints are
source-byte offsets qualified by `TextAreaVersion`.

## References, read-only views and errors

`Ref<TextArea>` provides checked `status()`, `textSnapshot()`, `insertText()`,
`setSelection()`, `undo()`, `redo()`, `clear()`, `refresh()` and `setReadOnly()`.
`textSnapshot()` owns its raw bytes and exact version; it remains valid after
later edits or view removal. References themselves observe the mounted view
weakly and fail after retirement.

Commands return `std::expected<TextAreaResult, ManagedError>`. The outer error
describes UI admission/lifetime failure. An admitted command's result retains
the original `TextDocumentError` separately from presentation errors. `accepted`
means a source/history mutation was accepted; `changed` also covers selection
and scrolling. A no-op can succeed without either flag. A layout failure after
acceptance does not roll back text or disguise the edit as refused. Stale
prepared text is retired; source/history commands remain available to repair
the document, and preparation can be retried.

`TextAreaConfig::result` observes explicit command outcomes on the UI owner
after state acceptance. Synchronization does not call it: external-model or
preparation failures remain available through `status().result`. Reentry through the same managed binding returns
`WOULD_BLOCK`; removing the view from the callback is supported. Clipboard
calls can also run user code. The binding rechecks view lifetime, document
identity/lineage/revision and selection generation after the service returns.
A changed source or selection refuses a captured Cut/Paste with `STALE` rather
than applying old offsets. A successful clipboard write may already have
occurred. Service exceptions are reported as checked failures.

`.readOnly()` or `options.readOnly` blocks view-originated writes, cut, Undo and
Redo while preserving navigation, selection and copying. Other writable views
and explicit application operations on the document remain available. Escape
does not undo accepted edits. All mutable document/view operations require the
serialized UI owner; shared ownership does not make the mutable model
thread-safe.

## Configuration and memory

| Setting | Default and scope |
| --- | --- |
| Source | Existing `TextLimits`: 1 MiB UTF-8 input; finite whole-buffer segmentation. |
| New internally created document history | 128 groups, 32 MiB logical retained records. |
| Explicit shared document | Its own configured limits/history remain authoritative. |
| Attached views | `FiniteTextDocumentOptions::maxViews`, default 32 live attachments. |
| Logical rows | `options.maxLines`, default 65,536 including the final empty line. |
| Prepared viewport | `options.maxFrameCells = 16,384`, `maxFrameBytes = 64 KiB`. |
| Clipboard payload | `options.maxClipboardBytes = 1 MiB`; whole-payload admission. |

These are separate admission/retention bounds, not a process RSS cap. Full-buffer
segmentation, snapshot history and each view's owning layout have costs
proportional to admitted finite text. This control is not the large-file
[read-only Viewer](document-view.md) or a promise to edit gigabyte files.
An oversized history group is refused in full; explicitly disabling history
allows edits without retained Undo. Theme, layout and navigation changes do not
edit source or create history.

Loaded `TextArea` settings accept `text`, `readOnly`, `history.*`, `limits.*`,
ordinary sizing, glyph-profile and frame settings. For example:

```text
scene{TextArea#notes{text="First\nSecond" width=80 height=10 history{maxBytes=33554432}}}
```

Unknown settings are rejected. An explicit shared document rejects conflicting
context `text`, history or text limits. Tab width, newline, viewport and clipboard
bounds are explicit `TextAreaConfig` options. Styles and themes use the existing
body, selected and caret style states; paint only reads prepared owning text.

Syntax integration is a separate stage. The common
[text annotation design contract](text-annotations.md) keeps semantic roles and
source qualification separate from theme colors and the one layout/paint path.
The current TextArea does not run a syntax backend.

`TextHistorySnapshot`, finite-document options and `ManagedError` gained fields.
Rebuild the library and its consumers together; do not combine new headers with
older installed libraries.
