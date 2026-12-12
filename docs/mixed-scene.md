# Compose text and images in one scene {#mixed-scene}

[Русская версия](ru/mixed-scene.md)

`SceneFrame` captures text, fills and immutable RGB image placements. It copies
selected text during submission, so preparation can run after the enclosing tree
frame ends. `prepareSceneFrame` resolves overlap into owning cells and visible
image fragments. This operation needs no terminal and performs no output.

For actual terminal graphics, use the optional [SIXEL component and illustrated
page example](sixel.md). It connects this pipeline to one native application
session in Windows Terminal, including WSL.

`RasterWriterProfile::screen_origin` selects absolute screen placement for
payloads with a transparent prefix. Its default preserves cursor-relative
providers. The SIXEL renderer requires screen-origin placement and an owned
DECSDM set mode, avoiding bottom-band scrolling. Rebuild binary consumers when
updating the SDK; exhaustive `InputProtocolEvent` visitors must also account for
cell-size and primary-device-attributes reports.

## Prepare an independent scene

The [complete example](examples/guide_scene_frame.cpp) places an image beneath a
caption. The caption's original text is destroyed before preparation. The result
contains cells and clipped image tiles; the example prints their dimensions and
does not draw terminal graphics. Its 8×16 metrics are an explicit host setting.

\include guide_scene_frame.cpp

Build `guide_scene_frame` in the [standalone guide project](examples.md), or
`portals_docs_scene_frame` with library tests. Installed consumers link
`portals::core` and include `<portals/scene_frame.hpp>`.

## Opaque composition

All commands share ascending z order; equal values preserve emission order across
text, fills and images. Widget coordinates and ancestor clips become surface
coordinates before collection. Source and complete destination preserve the
scaling map; each final clip identifies one visible fragment.

Text occupies complete terminal cell boxes. Upper text or fill removes underlying
image pixels from those boxes. An upper image touching a lower wide grapheme
removes the complete grapheme, including its continuation. Remaining cells retain
their background; a half glyph is never exposed. This is opaque cell-box
composition, with no font-pixel alpha blending or arbitrary rotation.

Shadow commands preserve the cell renderer's whole-grapheme rules. `OVERLAY`
restyles known foreground/background colors in the cell plane and leaves RGB image
pixels and their visible fragments unchanged. `SOLID` occludes images only where
it actually paints opaque cell footprints; texture holes, clipped footprints and
the excluded caster preserve lower image fragments. All operations retain the
same stable z order. Shadow clips use the ancestor decoration clip rather than
the caster's content clip.

Plain shadow values are copied. Textured shadows retain shared immutable paint
and tile handles, so their original widget/style owners may retire before
preparation. The scene's metadata ledger conservatively charges each command's
logical retained texture payload, including repeated handles; this is not a deep
copy or an allocator-capacity measurement. Texture tile bytes also count toward
`render.max_text_bytes`.

`SceneLimits` bounds command count, copied text, cell storage, retained metadata,
composition work and visible fragments. The default fragment limit is 64 for the
complete scene. Over-limit preparation rejects the whole result. Cancellation
publishes no partial scene. RGB resources retain their existing domain charges;
shared image handles do not duplicate pixels. These caps exclude allocator
overhead and application decoder caches and are not an RSS bound.

## Prepare and send a protocol transaction

`<portals/scene_writer.hpp>` supplies the separate output path:

1. `prepareSceneOutput` asks one shared `RasterRenderer` to encode the composed
   visible fragments. The provider receives immutable placement values and bounded
   `RasterPreparation` allocation/work services, without a committed baseline.
2. `SceneFrameWriter::submit` checks structural stamps, geometry, profile and
   byte limits. It calculates damage against the current committed frame and owns
   one immutable pending transaction. Submission performs no I/O.
3. `flush` advances the exact transport-owned suffix. Complete, consistent progress
   commits once. Deadline or stop without an error keeps the suffix retryable.

The provider owns image protocol bytes; the SDK owns cursor positioning, cell
diff, cleanup and restoration of affected placements. Changed graphics dirty
complete cell rows, so cell writes and every affected image are restored together.
A cell-only submission through `SceneFrameWriter` also cleans previous graphics.
Use the existing `FrameWriter` for a separate cell-only session; never run both
writers over the same output.

`SceneStamp` records binding, occlusion, viewport, capability and profile revisions.
The caller supplies the current structural stamp at admission. Source publication
is independent: a newer publication alone does not stale a prepared scene. A
prepared frame can wait while another frame is pending; its transaction is built
only after that pending frame commits, against the updated baseline.

The host must explicitly declare output capacity and a qualified immutable
`RasterWriterProfile`. Qualification covers cell-write and screen-clear graphics
erasure and transparent subcell padding. `validateSceneWriterOptions` rejects
missing guarantees before opening a terminal. Declaring a flag does not test a
physical terminal. A trusted native provider is not a sandbox for arbitrary
terminal escape sequences.

`RasterPreparationDomain` shares separate 32 MiB encoded and scratch resident caps
across all preparations, ready frames, pending output and committed leases. Each
allocation is charged once until its last owner releases it. Each preparation batch
has its own 64 MiB work cap by default. Configure the same domain in
`SceneFrameWriterOptions::preparation` and pass it to `prepareSceneOutput`; a writer
rejects preparations from another domain. The mixed writer defaults to a 64 MiB
batch cap; its transport capacity must explicitly permit it. Existing cell writer and terminal defaults remain
unchanged. Provider loops check cancellation at most every 4096 logical work
units; application decoders and caches have their own budgets.

Any transport error, exception or inconsistent accounting permanently poisons the
writer and invalidates committed belief. Quiesce and close that transport before
using another owner. Partial DCS recovery requires a separately qualified protocol
recovery path or a fresh parser; the cell encoder's CAN guarantee is insufficient.
Destruction performs no output or worker join. A committed frame records completed
byte transmission and does not acknowledge physical display.

## Opt into Application

`RasterWriterProfile::opaque_raster_updates` defaults to false. A host may opt in
only when each payload replaces every pixel of its final clip opaquely and leaves
all pixels outside it unchanged, including transparent positioning/padding and
palette side effects. With unchanged final fragment layout, a new image then
needs no preliminary cell-row erase. Changed cells, moved or removed fragments,
and viewport changes keep conservative cleanup and neighboring-image repaint.
This qualification does not promise atomic presentation by the terminal.

`SceneFrameWriterOptions::synchronized_updates` defaults to false. When enabled,
the writer encloses each nonempty cell-and-graphics transaction in DECSET/DECRST
2026. Both markers count toward output and work limits, and the final marker is
part of the retained suffix: the writer commits only after it has been sent.
An unchanged scene emits no envelope. The host must support synchronized output
and give this writer exclusive ownership of mode 2026. Terminal watchdogs may
release an incomplete update, so this option does not guarantee atomic display.

For native Application terminals, set `TerminalOptions::own_synchronized_output`
as well. The native owner resets mode 2026 during close, after joining pending
output and cancelling any incomplete control sequence. Custom transports must
provide the same recovery boundary. Neither option changes input processing.

`ApplicationOptions::raster` selects mixed collection and `SceneFrameWriter`.
Supply `ApplicationRasterOptions` with an owning renderer, qualified writer
profile, positive geometry and the accepted `RasterContext` domain. Set
`writer.output_capacity_bytes` to the real transport capacity and align
`ApplicationOptions::terminal.max_output_bytes` with that declaration.
`Application::create` supplies a bounded default preparation domain when none is
configured, then validates these settings without encoding or opening a terminal.
Supply `writer.preparation` explicitly to share or tune the resident budget.
Custom terminal adapters must honour the declared capacity.

Widgets keep using `Canvas::image` and ordinary text/fill submission. The runtime
captures their shared order, translates clips and prepares outside the tree frame.
Preparation runs synchronously on the session executor. Hosts that schedule it
elsewhere can transfer the owning scene and use the preparation/writer API directly.
Default Application, existing sinks and `renderFullFrame` retain the cell-only path.

`ApplicationCause` adds typed `SceneError` and `SceneWriterError` alternatives;
update exhaustive error visitors when rebuilding consumers. `RenderCommand`
retains its text/fill alternatives, and existing `FrameWriter` defaults remain.

This component supplies composition and output ownership. The optional
[SIXEL provider and native geometry negotiation](sixel.md) supply terminal output.
Streaming delivery and ready-made media/document views are separate layers.
The preparation-only example and capture fixtures do not qualify a physical
terminal's graphics behavior.
