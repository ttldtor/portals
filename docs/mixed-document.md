# Read a document containing text and images {#mixed-document}

[Русская версия](ru/mixed-document.md)

`ui::mixedDocument` displays styled UTF-8 text and block images in one retained
viewport. The SDK owns bounded source copying, worker layout, scrolling and atomic
frame publication. A book parser or other application provider supplies logical
text fragments and predecoded immutable `RasterImage` handles. It does not supply
screen rows or a widget for each paragraph.

## Run the example

Build with `PORTALS_BUILD_EXAMPLES=ON`; add `PORTALS_ENABLE_SIXEL=ON` for terminal
images. Run `portals_mixed_document_example` in a SIXEL-capable Windows Terminal,
either natively or from WSL. `--text` uses ordinary terminal text and placeholders.

```text
portals_mixed_document_example --help
portals_mixed_document_example --seconds 30
portals_mixed_document_example --text
```

The example generates a finite logical document on demand; it opens no book,
network connection or external decoder. Arrow keys and the wheel move by visual
rows, including inside an image. PgUp/PgDn move a viewport, Home/End select the
document boundaries, F6/Shift+F6 select a visible link and Enter follows it.
Tab/Shift+Tab move keyboard focus; the leading `>` identifies the focused view.
F10 exits. `--seconds` accepts 0 through 3600; zero, the default, waits for exit.

Help returns before opening the terminal or creating workers. Normal execution
temporarily owns terminal modes and an alternate screen; orderly shutdown restores
them. Resize or font zoom can invalidate the negotiated graphics grid: the example
restores the old session and reports that it needs restarting. Exit codes are 0
for success/help, 2 for invalid arguments and 1 for startup, rendering or cleanup
failure. The example does not modify files or settings.

The complete client is in [main.cpp](../examples/mixed_document/main.cpp), with its
application-owned [generated source](../examples/mixed_document/book.hpp) and the
shared [native setup helper](../examples/frame_stream/support.hpp). The source's
fixed literals and bounded fragments stand in for a parser; the library contains
no FB2, EPUB, MOBI or HTML parser.

## Bind the source

Create a `MixedDocumentSource` on the same UI thread as the receiving scene, then
pass it to `ui::mixedDocument(source, revision)`. A `ui::Ref<MixedDocumentView>` can
observe the mounted node. `revealMixedDocument`, `scrollMixedDocument` and
`setMixedDocumentModel` submit checked scalar intents; preparation runs later on
the scene's existing background executor. The replacement source must share the
old budget root so that overlapping old and new storage remains bounded.

The existing `setMixedDocumentModel` overload uses
`MixedDocumentFrameRetention::PRESERVE`: the view retains its accepted frame while
replacement work is pending. A compatible frame from the same resource can remain
visible; binding a different resource suppresses the old book while retaining its
ownership. For a presentation change that makes explicit text colors unsuitable,
pass `MixedDocumentFrameRetention::DISCARD` as the fifth
argument. Successful admission retires the view's frame, selected link and committed
anchor/row/end observations, even when source and revision are unchanged. Save the
logical anchor first and rebase/reveal it in the same UI dispatch if it must survive.
The document region may be empty until replacement commits; an error does not restore
the retired frame. Other scene/worker owners keep their immutable resources. Use the
default policy for ordinary navigation and reflow.

Relative row requests accumulate up to `MixedDocumentViewConfig::maxPendingRows`,
including the batch already being prepared. Further movement in the same direction
can finish that batch before preparing the remainder, so continuous input does not
continually restart the same work. A retreat or reversal can replace an obsolete
target. Home, End, typed reveal and source changes establish a new navigation base;
later relative requests apply to that base. Hidden or failed preparation does not
consume uncommitted movement; a source failure waits for explicit retry.

### Native reading columns

`MixedDocumentViewConfig::columnCount` requests one column (the default) or two.
Two columns are admitted when the content allocation fits two `minColumnCells`
widths plus `columnGapCells`; defaults are 32 cells per column and a two-cell gap.
A narrow allocation falls back to one column without changing the requested count.
Both columns use the same wrap width; an odd spare cell remains background.

This is one source projection and one immutable frame, not two independent views.
The worker projects `2 * rowsPerColumn` consecutive visual rows at the column
width. Paint maps the first half to the left column and the exact continuation
into the right. Paragraph spacing, wrapping, links and partial image rows keep
one reading order across the gutter. A raster crossing the boundary emits two
clipped commands for the same owning image; it does not allocate a combined image.
The existing source budget, worker pool, generation checks and atomic frame
commit cover both columns. `maxFrameCells` still bounds the whole physical
content allocation, including the gutter and spare cell.

```cpp
MixedDocumentViewConfig config;
config.columnCount = 2;
auto book = ui::mixedDocument(reference, source, revision, config);
```

`setMixedDocumentColumns(scene, node, count)` changes the request without
replacing the source. It preserves the accepted frame until reflow commits,
retires relative movement queued under the old layout, and retains explicit
reveal/Home/End intent. A changed wrap width preserves the first logical anchor;
an exact visual-row continuation is reused only under the same qualified layout.

`MixedDocumentViewStatus::effectiveColumnCount`, `rowsPerColumn` and
`visibleRowCapacity` describe the retained accepted frame, including while a
replacement prepares. All three are zero before the first frame or after
`DISCARD`; they do not predict the pending allocation. One-row movement remains
one visual row in reading order. Native PageUp/PageDown in two-column mode moves
one complete spread; the existing one-column one-row overlap is unchanged.
The final two-column spread can be partial and is not backfilled with repeated
rows. Further forward motion stops once the accepted frame proves final EOF.
Queued forward movement is admitted at most one spread at a time, then retired
at definitive EOF. Discovering EOF immediately after a full spread retains that
nonempty spread instead of publishing an empty frame.

End aligns the final spread when a global source origin proves the row phase;
that path streams the source in bounded worker quanta without loading the whole
document. A source that supplies only local predecessor context retains its
bounded final-window policy because a global spread phase is unknown.

Links start unselected: Enter does not follow a link until F6/Shift+F6 selects
one. The first forward/backward selection chooses the first/last visual group.
Adjacent text runs with the same complete typed target form one group across
wrapping and style changes; unlinked text or an image separates occurrences.
`selectMixedDocumentLink` and `selectedMixedDocumentLink` expose the same behavior
without source reads. A new complete frame clears selection so an old visual
index cannot activate a different target; failed same-revision preparation keeps
the selection in the retained last-good frame.

`MixedDocumentViewConfig::imageMaxWidth` caps image width in terminal graphics
units; zero uses only the viewport limit. `imageUpscale=false` also limits width
to the source image width, preserving small illustrations. `imageCentered=true`
centers the result in exact graphics units within the content viewport. Defaults
retain viewport-width scaling and left placement. Image aspect ratio, fractional
reading anchors and full underlying image ownership are preserved across resize.

\snippet mixed_document/main.cpp mixed-document-scene

The optional graphics path uses the same raster context domain and captured
metrics as `ApplicationRasterOptions::writer.geometry`. The view reads the
configured `Application::rasterGeometry()` snapshot without terminal queries.
Its paint hook emits ordinary `TextCommand` and clipped `Canvas::image` commands
from the committed frame. The existing mixed-scene collector, renderer and single
output owner perform composition, encoding and transport.

## Publish bounded source fragments

Each text block can opt into paragraph layout with the final `MixedSliceBuilder::text`
argument, a `MixedParagraphFormat`. Its default keeps grapheme wrapping. `WORD`
wraps at ASCII spaces, trims row edges and preserves interior spaces; an overlong
word falls back to bounded grapheme wrapping. `PREFORMATTED` preserves spaces and
line breaks and expands tabs at `tabColumns` stops (four by default), retaining
the authored tab column across soft wraps. Neither mode buffers a whole paragraph.

Set `hyphenation` to `TextHyphenationLanguage::ENGLISH_US` or `RUSSIAN` to opt
`WORD` paragraphs into native discretionary hyphenation. `NONE` is the default;
other wrap modes ignore the setting. The scanner completes at most 64 letters
of one whitespace-delimited token, across fragments and worker quanta. Only
plain letters in the requested script are supported; punctuation, URLs, digits,
mixed scripts, combining marks and longer tokens keep ordinary word/grapheme
wrapping. Quantum boundaries do not change the chosen breaks. A legal
break may fill the current row even when the whole word fits on a fresh row.

The displayed `-` occupies one cell and maps to an empty original-byte interval
at a real grapheme boundary. Source bytes, source copying/search and typed
bookmarks retain the canonical spelling. Style/link metadata follows the preceding
grapheme; the next row begins at that same original boundary. The final line stays
left-aligned under `JUSTIFY`. Applications can also call `hyphenateWord` from
`<portals/text_hyphenation.hpp>` for fixed-capacity original byte boundaries;
it allocates nothing and retains no input. [Pattern data and licenses](../vendor/hyphenation/README.md).

`alignment` accepts `LEFT`, `CENTER`, `RIGHT` or `JUSTIFY`; justification stretches
interior gaps only on nonfinal wrapped `WORD` rows. `leftInset`, `rightInset` and
`firstLineIndent` are fractions of viewport width. They are clamped to [-1,1]
and rounded to the nearest cell; negative left/right insets become zero. Large
insets are reduced proportionally to retain two content cells when possible.
A negative first-line indent produces a hanging paragraph. `spaceBefore` and
`spaceAfter` are nominal row counts, rounded after clamping to the source option
`maxParagraphSpacingRows` (two by default; zero hides paragraph spacing).

Optional `rowBackground` fills each logical text row across the content width,
including unused cells, horizontal insets, wrapped continuations and explicit
empty preformatted rows. It excludes the focus gutter and paragraph spacing.
Run backgrounds, including search and link highlights, are painted over that
fill. Omitting the value preserves the existing appearance. This is presentation
metadata: it adds no source spaces or anchor positions.

Send the same complete format on every continuation, including an empty fragment
closing the block. Invalid enum values, nonfinite geometry and invalid tab stops
poison the slice before text copying. The projector also checks cross-page
continuations. Source anchors always address the original supplied UTF-8 bytes:
trimming, tab expansion and justification never invent source positions.

Style/span endpoints are strict grapheme boundaries by default. An adapter whose
canonical spans split a grapheme can explicitly select `CLUSTER_FIRST`; the first
scalar's style and typed link then apply to that whole grapheme across source
chunks. This option never permits an anchor inside a UTF-8 scalar, grapheme or
CRLF pair. Supply the adapter's canonical text; `WORD` does not collapse interior
spaces. Existing terminal-control escaping still applies.

Implement `MixedDocumentProvider::read` on a worker. The command contains an exact
source revision, a provider-validated entry/cursor and finite fragment, byte and
span capacities. Append through `MixedSliceBuilder::text` and `image`; check every
append result. A sticky append failure rejects the complete page even if a provider
ignores it. Return the explicit continuation and `SourceEdge`; a short read is not
EOF. A cursor's namespace does not prove its data revision: validate its opaque
token against `command.revision` in the provider.

Text offsets and style/link span intervals refer to original block-relative UTF-8
bytes. Pages may split scalars and graphemes; the projector retains bounded carry
and validates complete boundaries before shaping runs. Fragments of an unfinished
paragraph continue with the same stable `RowId` and exact next byte offset.
Paragraph length is independent of page and worker limits. Invalid UTF-8, invalid
style boundaries or a cluster larger than `maxClusterBytes` produce a typed error.

`hasGlobalOrigin()` explicitly promises that ENTRY begins at the first logical
block, at byte zero for text. Its default is false. Home, absolute row navigation
and replay beyond an unproven local origin require this proof. ENTRY alone does
not establish it. `resolve` proves that a typed text/image target still exists;
its text cursor starts at the block's byte zero. Cross-revision remapping is
opt-in; stale or deleted blocks never activate an old ordinal.

A provider with ordered blocks can also return a
@ref portals::MixedBlockContext "MixedBlockContext" through `MixedAnchorResolution::context`.
Its `previousBlockStart` names the immediate predecessor; an empty predecessor
proves that the resolved block is first. `lastBlockStart` names the actual final
block. Both hints are owning anchors in the requested resource and revision,
using text byte zero or image fraction zero. Predecessors may cross text/image
kinds. An indexed document can compute them from block metadata without
decoding offscreen images.
The source exposes validated hints through
@ref portals::MixedDocumentSlice::blockContext "MixedDocumentSlice::blockContext()".
Leave the context absent when the provider cannot supply this proof.
Rebuild provider implementations and consumers together with the SDK: the
extended resolution value changes the compiled interface.

With this context, relative navigation replays the current block and only the
predecessors needed to fill the viewport. End starts at the final block and
extends backward when that block is short. The retained frame records its exact
row within the starting block, including paragraph spacing and image rows;
its logical anchor alone cannot identify every visual row. Layout or revision
changes invalidate this row position. A scoped frame has no global row number
until a document origin is proven. Providers without context keep the bounded
prefix-replay path.

A context-backed typed reveal near definitive EOF fills preceding rows before
publication, so later relative movement starts from the same complete viewport
regardless of input batching. The requested logical mark remains the reveal
target; the displayed first anchor can precede it. A document shorter than the
viewport displays all available rows.
Relative input queued while the reveal is preparing applies after this displayed
base commits.

Provider operations are serialized within one source. If one provider is shared
by several sources, it must synchronize its own callbacks. Keep the source owned
through each synchronous `load`. No provider buffer, page, widget or UI borrow
escapes into a background continuation.

Serialization uses a cancellable permit: waiting calls retain only their bounded
control/work credit, and reserve pages after acquiring it. Provider code and
credit destruction run outside the source state mutex. Same-thread recursive
`load` returns `WOULD_BLOCK` before admission. Do not wait for a child `load` on
the same source or form cyclic dependencies across sources. Cancellation wakes a
waiting caller; an executing decoder must still observe its stop token and return.
`remapsAnchors()` and `hasGlobalOrigin()` are immutable capabilities captured when
the source is created, so the UI can inspect them without invoking provider code.

## Budgets and publication

Use one `SourceBudget` for the source, provider-owned retained/scratch storage,
view, source pages and worker projections. Set `RasterOptions::budget` to that
root before creating images. Foreign or unbudgeted image handles are rejected;
a clipped image retains the full original allocation. Preparation can share the
root through the conservative `RasterPreparationLimits::budget` quota described
in [raster resources](raster-resources.md). Writer transaction and native transport
buffers keep their separate output-capacity limits; this is not a process RSS cap.

The source publishes independently owned raw pages. A visible frame is a separate
complete projection, qualified by resource, data revision, UI generation, viewport,
width policy and graphics metrics. With the default PRESERVE policy, failed,
cancelled or stale work leaves any retained last-good frame owned and readable.
Explicit DISCARD retires that view reference before preparation and does not restore
it on failure. Hide, removal and zero-size content retire the
view's jobs without joining the application's executor. Already running cancelled
work remains charged until it actually finishes.

When the existing layout is current, compatible worker continuations can resume
between paints. Replacing the visible frame still requires the complete,
layout-qualified projection.

`MixedDocumentViewConfig::workerQuanta` limits consecutive projection advances in
one worker job (1–255, default 1). Each advance retains the `workBytes` allowance;
READY, an error or cancellation ends the batch early. A larger value reduces
UI/executor handoffs for navigation that crosses many source pages, but keeps a
shared worker occupied longer. This is a work-count limit, not a time guarantee:
provider callbacks must still cooperate with cancellation. Frames publish only
after the same complete, layout-qualified projection; intermediate work is hidden.

`mixedDocumentViewStatus` returns the logical reading anchor, optional proven
global row, preparation state and last error without source reads. A preparation
failure does not repeatedly resubmit itself. Navigation, resize or an explicit
zero-row `scrollMixedDocument` retries after capacity or source availability changes.
The scene receives one managed diagnostic for that failed intent. Before the first
successful frame, the view shows a bounded error caption instead of an empty body.

## Limits

This first viewport lays out block images with aspect-preserving fit-width.
Text supports grapheme-safe word wrapping, preformatted paragraphs and the
paragraph formatting described above.
Zoom/pan, source-image tiling, inline images, tables and Markdown parsing are
separate capabilities. Global navigation can incrementally replay a source prefix;
it retains bounded pages rather than indexing or materializing the whole book.
An atomic row or cluster that cannot fit a configured quantum reports
`PAGE_TOO_LARGE`. Image anchors use a vertical fraction with resolution 1/65536.
Search engines and contents lists stay with the application and reveal their
results through the same typed anchor API.

## Structured block gutters and table rows

Ordinary `MixedSliceBuilder::text` calls and `MixedParagraphFormat` remain the
same. Opt into `structuredText` when a paragraph needs quote/list gutters, a
preformatted soft-wrap marker or a table-row descriptor. Pass a borrowed
`MixedParagraphStructure` as the last argument; the builder validates it and
copies it into the owning source-page arena before returning. The provider may
reuse or destroy its temporary structure immediately after a successful call.
Unstructured fragments do not retain the fixed structural descriptor.

Quote positions retain the order of mixed quote/list nesting. Fixed-cell gutters
are clamped when necessary to leave readable content, and marker bytes are
printable ASCII. `markSoftWrap` reserves a gutter for preformatted continuations;
authored line breaks remain distinct. These decorations have no source-byte
mapping. Search and bookmarks continue to address original canonical bytes.

For a table row, `structure.table` describes a consecutive visible column window
and the total column count. Publish that descriptor as an empty fragment at
byte zero with `blockEnd=true`, no style spans and the canonical full-row byte
count in `sourceBytes`. This descriptor is a table instruction, not a claim that
the canonical row contains zero bytes. Each cell has its original `[begin,end)`
range, alignment, preferred width and a provider-qualified start cursor in the
same source. The provider proves that each cell start establishes an independent
Unicode/word/tab context. Arbitrary ordinary paragraph offsets are not restart
proofs; the general `resolve` contract still starts at block byte zero.

Raw cell reads return the original row ID and canonical offsets. They must not
return another table descriptor, change span policy, supply an image, or report
`blockEnd` before the actual row end. A cell end is separate from a paragraph end.
Continuation cursors remain valid even when a read reaches the last cell.

The projector advances separate bounded decoders for visible cells and composes
one row at a time. It does not retain every row of the table or rescan a long
cell from its beginning for each screen row. Decoder scratch, retained source
pages, isolated Unicode text owners and published rows remain charged to the
same budget. Limits can reduce the visible window; they do not silently discard
columns. An overflowing header shows the visible column range. Applications
choose navigation keys and update their provider's window while preserving the
canonical anchor. `mixedDocumentViewStatus().table` reports the first table in
the accepted current-revision frame without source reads; it is absent for a
stale retained frame.

`MixedDocumentViewConfig::showFocusMarker` defaults to `true`. Set it to `false` to hide the keyboard-focus marker, or use `setMixedDocumentFocusMarker(scene, node, show)` to change it while mounted. This is a paint-only setting: the one-cell gutter, accepted frame, source, logical anchor, columns and keyboard focus do not change. Keyboard navigation remains active while the marker is hidden.

## Explicit text/image anchor remapping

A provider that declares remapsAnchors() may resolve a logical mark to a text
position or an image fraction in the same resource and stable block, including
a kind change within one revision. The provider proves the actual target
position; bytes are never numerically reinterpreted as image fractions.
Providers with the default false capability must preserve the input kind.

Optional block context is a proof about the actual target presentation. Supply
canonical starts in the actual visual kind, including the same-block last hint.
If a lazy generated block has not been prepared and its kind is unknown, omit
the optional context; do not return an unproven text hint or render hidden
blocks merely to construct navigation hints. Normal global navigation remains
available for providers that declare a global origin.
