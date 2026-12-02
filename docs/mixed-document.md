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

Relative row requests accumulate up to `MixedDocumentViewConfig::maxPendingRows`,
including the batch already being prepared. Further movement in the same direction
can finish that batch before preparing the remainder, so continuous input does not
continually restart the same work. A retreat or reversal can replace an obsolete
target. Home, End, typed reveal and source changes establish a new navigation base;
later relative requests apply to that base. Hidden or failed preparation does not
consume uncommitted movement; a source failure waits for explicit retry.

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

`alignment` accepts `LEFT`, `CENTER`, `RIGHT` or `JUSTIFY`; justification stretches
interior gaps only on nonfinal wrapped `WORD` rows. `leftInset`, `rightInset` and
`firstLineIndent` are fractions of viewport width. They are clamped to [-1,1]
and rounded to the nearest cell; negative left/right insets become zero. Large
insets are reduced proportionally to retain two content cells when possible.
A negative first-line indent produces a hanging paragraph. `spaceBefore` and
`spaceAfter` are nominal row counts, rounded after clamping to the source option
`maxParagraphSpacingRows` (two by default; zero hides paragraph spacing).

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
width policy and graphics metrics. Failed, cancelled or stale work leaves the last
good frame owned and readable. Hide, removal and zero-size content retire the
view's jobs without joining the application's executor. Already running cancelled
work remains charged until it actually finishes.

`mixedDocumentViewStatus` returns the logical reading anchor, optional proven
global row, preparation state and last error without source reads. A preparation
failure does not repeatedly resubmit itself. Navigation, resize or an explicit
zero-row `scrollMixedDocument` retries after capacity or source availability changes.
The scene receives one managed diagnostic for that failed intent. Before the first
successful frame, the view shows a bounded error caption instead of an empty body.

## Limits

This first viewport lays out block images with aspect-preserving fit-width.
Text wraps at grapheme boundaries; word wrapping, paragraph alignment and richer
typography remain separate rich-text work.
Zoom/pan, source-image tiling, inline images, tables and Markdown parsing are
separate capabilities. Global navigation can incrementally replay a source prefix;
it retains bounded pages rather than indexing or materializing the whole book.
An atomic row or cluster that cannot fit a configured quantum reports
`PAGE_TOO_LARGE`. Image anchors use a vertical fraction with resolution 1/65536.
Search engines and contents lists stay with the application and reveal their
results through the same typed anchor API.
