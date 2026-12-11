# Large image viewport {#image-viewport}

[Русская версия](ru/image-viewport.md)

ImageViewport displays a bounded owning crop of a logical image. The SDK computes
fit-page, fit-width, actual-size, percentage zoom and two-axis pan. Application
providers supply metadata and already resampled RGB tiles on workers. A logical
original may exceed the resident RasterImage limits.

## Bind a source

Create ImageViewportSource on the scene's UI thread using a provider, its existing
SourceBudget root and the RasterContext domain accepted by native raster paint.
The host supplies the same background executor and mixed raster setup described
in [raster resources](raster-resources.md) and [application](application.md).

\snippet guide_image_viewport.cpp image-viewport-mount

The complete [headless source client](examples/guide_image_viewport.cpp) generates
a virtual 12000×18000 image while allocating only a 240×160 output tile. Build and
run the portals_docs_image_viewport target with PORTALS_BUILD_TESTS=ON. It opens
no terminal, files or network connection.

ImageViewportConfig initializes mode/zoom/pan and configures arrow/wheel step,
zoom increment and drag. The leading > marks keyboard focus; Tab and Shift+Tab
use the ordinary scene router. Arrows and wheel move by terminal-cell graphics
units. PgUp/PgDn move one viewport. Home/End reach image boundaries. Ctrl+Up/Down
change zoom. Left drag pans while the host supports pointer capture/motion.
These actions never change the application's page index.

Use setImageViewportMode, setImageViewportZoom, setImageViewportPan and
panImageViewport between frames. setImageViewportAnchor restores a normalized
original-image center. imageViewportStatus distinguishes requested settings
from committed clamped pan/scale/crop and reports boundary flags. Explicit zoom
is clamped to the source's configured inclusive range (25…800 percent by default).

The first source begins at top-left. Resize, mode and zoom preserve the committed
normalized original-image center, then clamp to the new boundaries. Integer
dimensions round upward; pan derived from an anchor rounds to the nearest pixel.
Empty viewports schedule no provider work.

## Provider and ownership

Implement ImageViewportProvider::metadata(requestedRevision,stop) and sample.
Both operations must serve the exact positive UI-requested revision or return
REVISION_CHANGED. The provider must validate real backing-file/content changes;
copying a revision number onto unstable bytes is insufficient. The source checks
metadata again after sampling and compares the revision and original extent.

\snippet guide_image_viewport.cpp image-viewport-provider

The sample request contains the complete scaled extent and a half-open crop in
that scaled image. Return exactly crop.width×crop.height pixels. The image must
have the actual shared budget root and raster domain supplied to source creation.
The SDK rejects foreign roots/domains, wrong extents and revision mismatches.

Reserve provider-owned and transitively retained full RGB owners, caches, work
buffers and tiles on that same root before allocating. Opaque non-escaping scratch
inside a codec may follow explicitly documented separate codec limits; root credits
do not cover it and imply no RSS guarantee. Retained RGB owners cannot use this exception.
Keep credits until the actual owner is freed, even if only a crop is visible. The
SDK's source/control/work/frame reservations and both old/pending tiles share that
root. Capacity counters represent requested capacities and conservative metadata
allowances, not process RSS. Provider calls are serialized per source by a cancellable
permit without holding a source mutex across user code. Same-thread source reentry
returns WOULD_BLOCK before admission; providers shared across sources must synchronize
that sharing. Cancellation cannot forcibly interrupt a blocking codec.

## Replacement and limits

A different logical page needs a new source identity, even when both pages use
content revision 1. setImageViewportSource admits a replacement on the existing
budget root. Commit verifies resource, exact revision, UI generation, viewport and
captured raster metrics. A failed same-page intent preserves its last good owner.
The existing overload uses `ImageViewportFrameRetention::DISCARD`: storage may
remain charged during replacement, while different-source pixels are hidden.
The explicit `PRESERVE` overload may keep the preceding owning frame visible while
the replacement prepares or fails, provided its viewport, raster geometry and
resource domain still match. Requested and committed identities remain distinct
in status. A committed anchor belongs to the committed page and must not be used
as a bookmark for the requested page. Switching books should use `DISCARD`; a
later `PRESERVE` cannot revive a discarded page before a new frame commits.
This policy does not promise atomic presentation by the terminal.

Defaults preserve one resident tile/frame boundary: 1920×1080, 2073600pixels and 8 MiB.
Original metadata has a separate configurable 2^36 pixel limit. A visible crop that
exceeds configured tile bounds returns PAGE_TOO_LARGE; no partial viewport or silent
cap increase is published. This first control uses one owning visible tile. It does
not add a multi-tile compositor, parser, codec, renderer, writer or worker pool.

Preparation failures appear in status and the managed error observer. There is no
capacity/error polling loop; retryImageViewport explicitly retries, and a new valid
intent may prepare again. Hide/removal cancels the scoped waiter without joining
workers. Paint emits only clipped Canvas::image commands from a committed immutable
tile; it performs no metadata query, decode, resample, I/O or worker wait.

