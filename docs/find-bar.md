# FindBar {#find-bar}

[Русская версия](ru/find-bar.md) · [LineEdit](line-edit.md) · [Control examples](control-examples.md)

Use FindBar to navigate literal matches in a bounded document, an immutable model, or a streaming Viewer source; it does not edit or persist the source. See [FindBar limits and API](../include/portals/find_bar.hpp). The complete examples below show both the document and model paths.

`FindBar` combines a one-line query editor, Previous/Next/Clear buttons and a
summary of the accepted query's results. The document overload owns one bounded
UTF-8 document and searches it synchronously. The [model-backed overload](#find-bar-model)
searches an immutable model snapshot on a worker. The first program below searches a model; a second loads the bounded document
overload from scene text.

## Ordinary C++ program

Build `portals_find_bar_example` with examples enabled and run it in a terminal.
The travel notebook keeps three immutable notes in a model. Enter `charger`:
the bar finds three matches across two notes. F3 and Shift+F3 move between them
and wrap. The **Selected note** frame shows the matching note's title and text;
bold underlined characters identify the exact selected range. The third note
contains no match for that query.

[Complete source](../examples/find_bar/main.cpp)

![Nord: typing a query, moving between notes, no results and clearing.](images/findbar-notes-dark.gif)

![Latte: the same search and selected-note preview.](images/findbar-notes-light.gif)

\include find_bar/main.cpp

The **Find** frame separates the editable query, navigation and result summary
from the read-only note preview. Tab and Shift+Tab move between controls; the
Themes button opens Nord/Latte selection. F10 exits through the standard runner.
Search uses the model-backed worker projection described below. Its selected
callback updates only the small preview; it does not scan the model on the UI
thread. The sample reads and writes no files.

An empty query and a query with no results both clear the selected-note preview.
Clear empties the query; Ctrl+Z follows the editor's normal history. Matching is
literal and case-sensitive: `Charger` does not match `charger`.

## Loading the control from a scene resource {#find-bar-resource}

The resource version declares `FindBar` by its built-in name. C++ obtains the
typed reference and connects two ordinary button handlers to replace the
document and query. A resource does not declare executable callbacks.

[Complete resource program](examples/guide_find_bar_resource.cpp)

\include guide_find_bar_resource.cpp

In `CONFIGURATION` resources, `FindBar` accepts `document`, `text`,
`maxDocumentBytes`, `maxMatches`, `previousLabel`, `nextLabel` and `clearLabel`.
It also accepts the ordinary editor settings `editMode`, `readOnly` and nested
`limits` (`maxInputBytes`, `maxClusterBytes`, `maxGraphemes` and `maxCells`).
The defaults are an empty document and query, a 65,536-byte source limit, 4,096
stored matches, the captions “Previous”, “Next” and “Clear”, `IMMEDIATE` mode,
editable input and query limits of 1,024 input bytes, 1,024 cluster bytes,
1,024 graphemes and 2,048 display cells. The hard source, query-byte and stored
match ceilings are 1 MiB, 16 KiB and 65,536 respectively.

Both forms use the standard scene runner. No client-side control registration,
terminal emulator, replay loop or persistent storage is involved.

## Matching and result limits

Matching is exact, case-sensitive UTF-8 byte matching, with both ends of each
accepted result required to be boundaries in the source's grapheme segmentation.
The control does not normalize Unicode: canonically equivalent strings such as
`é` and `e` followed by a combining acute accent remain distinct. It does not
case-fold, use locale rules, or apply regular expressions. A query is one line
and follows the normal `LineEdit` input policy. Source text may contain line
breaks (including CRLF) and tabs. The preview applies the terminal text policy to
control clusters and shows placeholders where appropriate; it is not a multiline
or tab-expanded viewer.

Overlapping matches count. In `aaaa`, the query `aa` has three results, starting
at byte offsets 0, 1 and 2. An empty query and a query with no matches are normal
states with no selected match. A newly accepted query selects its first result.
Navigation wraps only through retained results.

The default source limit is 65,536 bytes and the default stored-result limit is
4,096. The control retains the first results and detects whether another valid
match exists; when so, it reports a truncated count and does not claim an exact
total. Hard ceilings are 1 MiB for source bytes, 16 KiB for query bytes and
65,536 stored matches. A configured limit above its hard ceiling is invalid.
Query byte, grapheme, cluster and display-cell limits come from the ordinary
editor configuration; its default byte limit is 1,024. The zero source limit
admits only an empty document, and the stored-match limit must be positive.

Source bytes are admitted before `FindBar` copies them. A scene resource parser
or external text resolver may already have allocated its input before the
control can apply its own limits. Invalid UTF-8, an input-limit violation and
invalid configuration are reported as errors; empty and no-match results are
not errors. The document-backed form is synchronous and bounded by these limits.
For worker search over a model, use the overload below. Neither path provides
regex, replacement, automatic file loading or large-file indexing.

## Accepted queries and editing modes

The default mode is `IMMEDIATE`: accepted editor values publish the
corresponding search results. `ON_COMPLETION` and `EXPLICIT` keep the prior
accepted results while the visible draft differs from the accepted query. The
summary identifies that it is showing prior results, and navigation continues
through those results; it does not confirm the draft implicitly. Ordinary
`LineEdit` confirmation, focus-loss, Escape and Undo behavior remains in force.
In `ON_COMPLETION`, focus loss can confirm the draft according to the editor's
existing rules. See [editing modes](line-edit.md).

Clear is an explicit user command. It clears the query and results immediately,
including in deferred modes. Undo restores the query through the editor's
normal history; with a deferred mode, the restored draft's results change only
when that mode confirms it. Read-only mode blocks user typing, history and the
Clear command. A deliberate programmatic text assignment remains governed by
the existing editor policy. Read-only mode still permits document replacement
and navigation. When the whole control is disabled, user input, Clear and
navigation are blocked and its children do not receive focus or input.
Programmatic document replacement remains available while disabled or hidden.
Programmatic query assignment follows the editor's existing policy.

## Replacing documents and retaining matches

Each accepted document replacement creates a new result identity, even when
the replacement bytes are equal to the previous document. Existing ranges
remain readable from their owning `FindMatch` snapshots, but they no longer
identify a result in the current search. Publishing a changed accepted query
also creates a new identity; editing only a deferred draft leaves the prior
accepted results current. Navigation changes the selected ordinal within the
same result identity. The checked `current(match)` observation tests result-set
identity, independently of the current selection.

`FindMatch` is a small copyable owning handle. Its `text()` and `context()` return
borrowed views into that handle's immutable snapshot. A view stays valid only
while that particular handle remains alive and unassigned; copying the handle
extends the data lifetime only through the copy. It does not keep the scene or
control alive. A valid handle reports half-open UTF-8 byte offsets, its
one-based position, the number of stored results and whether that list was
truncated. `context(maxBytes)` defaults to 256 bytes, includes the selected
match and ends on grapheme boundaries; if the match alone is larger than the
requested budget, the context is empty. The summary explains when a selected
match is too large for its preview.

## Checked commands and diagnostics

`Ref<FindBar>` provides short `next()`, `previous()`, `clear()` and
`document(text)` commands for ordinary event handlers. They return `bool` and
report technical failures through the existing scene diagnostic collector.
The checked alternatives `navigate(direction)` and `replaceDocument(text)`
return typed results without automatically reporting technical failures.
`clearQuery()` returns the editor's `EditorCommandResult`: it reports technical
failures once and retains the diagnostic receipt; call `.result()` for its
checked `TreeError`. Empty and no-match navigation return no selected match;
they are not diagnostic failures.
Read and mutation operations follow the existing managed-reference thread and
frame rules.

The selected callback is synchronous and receives an owning `FindMatch` value.
It does not run for the initial mount. Query validation, search preparation or
publication failure keeps the prior accepted results; a rejected query remains
visible as the editor draft. After a coherent result is published, a selected
callback exception is surfaced as `CALLBACK_FAILED` but does not undo the
published search state. A presentation failure after publication likewise keeps
the accepted query and results; its original typed error is retained and the
selected callback is not invoked. Failures before publication keep the last-good
accepted results. Replacement editing and persistent storage remain outside this control's contract.
The following model-backed path has its own asynchronous preparation and failures.

## Search an immutable model in the background {#find-bar-model}

Include `<portals/ui_model_find.hpp>` for the additive model-backed overload.
Pass the scene's `ManagedModel<T>`, a shared immutable `ModelSnapshot<T>`, or an
owning checked `RowCollection<T>`, followed by a worker-only projection returning
`string_view` borrowed from `const T&`. The ordinary collection adapter creates its
model during checked mount; callers do not need to store jobs or binding tokens.

[Complete native source](examples/guide_model_find.cpp):

\include{lineno} guide_model_find.cpp

Search runs on the existing background executor, with no synchronous UI fallback.
The projection, provider reads and reachable captures must be transitively safe for
worker access and deletion. Do not capture a UI ref, scene, mutable model or
`ModelFrame`. An immutable source pin owns rows for the worker; the same shared
prepare pin is used by the scene's views. A matching completion is installed only
after current pins are known, so a source change in the same dispatch cannot admit
an old result. Query changes revoke the old identity even when the queue is full;
the newest intent retries without another key. Deferred editing modes retain their
ordinary confirmation boundary.

Defaults in `FindBarConfig::search` are 100,000 source rows, 32 MiB of projected
UTF-8, 1 MiB per row, 16 KiB per query and 4,096 retained matches. The editor's own
query limits also apply. Limits are configurable, distinct from the document-only
`FindLimits`. Literal matching stays case-sensitive and grapheme-aligned, without
normalization or fuzzy matching. Several matches may belong to one model row;
`FindMatch::rowId()`, `sourceRevision()` and `queryGeneration()` identify their
source and request. Retained match handles own their text, not a control.

An empty query starts no worker job. While a query is pending the bar says
**Searching...**. `searchFailed` receives the current `FindSearchError`; stale
successes and errors cannot replace a newer result. Backend/transport failures use
the existing typed managed diagnostics. `document()` is invalid for this overload:
publish a new immutable model snapshot instead. Loaded scene FindBar remains the
bounded document form; arbitrary model projection is supplied in C++.

Preparation does not promise constant-time UI reclamation: releasing the last
source/result owner can destroy its domain payload on UI. The byte caps cover
projected/result data, not arbitrary transitive storage inside `T`. Use immutable
provider ownership with a suitable release policy for large domain payloads.


## Styling reference {#find-bar-styling-reference}

`FindBar` is a layout root. Its children are `LineEdit.find-bar-query`, `Button.find-bar-previous`, `Button.find-bar-next`, `Button.find-bar-clear`, and `Label.find-bar-summary`. Style these targets independently. The editor paints normal/focused/disabled, selected and caret; buttons use normal/focused/disabled. The summary label is not a focus target by default and uses normal/disabled. Search result status is not a PSS state. `FindBarAppearance::navigationStyle` and `summaryStyle` are manual `ControlStyle` defaults; `layout` is `LinearOptions` and `policy` is `SizePolicy`. Navigation captions are configuration content, not PSS glyph properties.

The common paint properties apply to each painted target:

| Property | Value |
| --- | --- |
| `foreground` | `#RRGGBB` text/ink color |
| `background` | `#RRGGBB` fill color |
| `bold` | `true` or `false` |
| `italic` | `true` or `false` |
| `underline` | `true` or `false` |

Manual `ControlStyle` defaults use terminal colors, normal text, bold focus and italic disabled text. Theme and PSS declarations override individual manual fields; unspecified fields retain lower-layer values, including explicit `false`. A selector without a state supplies all variants. See [cascade and selectors](styling-guide.md) and [styles](styles.md).

Layout properties `width` and `height` accept nonnegative cell counts, `auto`, `fit-content`, or `flex(positive weight)`; `min-width`, `max-width`, `min-height`, and `max-height` accept nonnegative cell counts. They require selectors without state or `:read-only`; Except for `min-width`, these size declarations are runtime PSS only. Conflicting widget bounds reject the update and retain the previous style and geometry; constraints and recipe precedence are explained in [layout](layout.md). These affect allocation, not the glyphs themselves.

```pss
LineEdit.find-bar-query { min-width: 16; }
Button.find-bar-next:focused { background: #245070; }
Label.find-bar-summary { italic: true; }
```

## Search a streaming Viewer source {#find-bar-viewer}

Include `<portals/ui_document_search.hpp>` and bind `ui::findBar(searchRef, viewerRef)`
to a `ui::Ref<DocumentView>`. For file-backed LogView, the same overload accepts
`ui::Ref<LogView>`. This path retains one selected result instead of a bounded
prefix of all hits; Previous/Next navigate the whole source. See the
[complete Viewer example and limits](document-view.md#document-view-search).
Other LogView model families keep their own model search capabilities and do not
implicitly become byte-file sources.

The file-backed LogView retains its existing UTF-8 record-size policy; binding
search does not remove that view's record limits. Use DocumentView for a document
with arbitrarily long logical lines. Both paths avoid materializing the entire
source in memory.
