# Stream RGB frames into Canvas {#frame-stream}

[Русская версия](ru/frame-stream.md)

`FrameStream` delivers immutable RGB images to a ready `CanvasView`. The SDK owns
the latest-frame channel, wake registration, view lifetime, background renderer
preparation and output acknowledgement. The application owns its media source,
decoding, source timing and final source-thread cleanup.

There are no codec, network or external-process dependencies in this API. The
channel and view belong to `portals::core`; a terminal protocol provider such as
the optional [`portals::sixel`](sixel.md) remains a separate choice.

## Run the complete example

Build with `PORTALS_ENABLE_SIXEL=ON` and `PORTALS_BUILD_EXAMPLES=ON`. Run
`portals_frame_stream_example` in Windows Terminal, either natively or from WSL.
It generates a 60 FPS RGB source and caps scene output at 25 FPS. Source and
output counts may differ because pending publications are replaced. The ordinary
caption remains terminal text.

```text
portals_frame_stream_example --seconds 5
portals_frame_stream_example --help
```

The source finishes after five seconds by default; `Q`, Escape and F10 exit
earlier. `--seconds` accepts 1 through 3600. Help exits without opening a terminal
or creating a source thread. Exit codes are 0 for success/help, 2 for invalid
arguments and 1 for startup, source, rendering or cleanup failure. The example
temporarily owns terminal modes and an alternate screen and restores them on
orderly exit. Resize or font zoom requires restarting the native example to
negotiate a new graphics grid.

The example scales its finite preparation work allowance to the negotiated
window pixel area. This covers enlargement of the small generated source;
the SDK defaults and its storage and output limits remain unchanged. Application
failures report their phase and cause, including a writer `WORK_LIMIT` or a native
terminal error code.

See the [complete source](../examples/frame_stream/main.cpp) for all setup,
checked errors and source cleanup. No terminal window is opened by the help test.

## Attach before starting the source

Create resources and the stream in the same domain used by
`ApplicationRasterOptions::writer.geometry.resource_domain`:

\snippet frame_stream/main.cpp stream-domain

Configure the renderer, qualified writer profile and graphics-cell geometry as in
the [SIXEL startup example](sixel.md). The checked `require` helper in the complete
source reports a failed operation. With those options prepared, attach the
consumer before moving the producer into the source thread:

\snippet frame_stream/main.cpp stream-view

`ui::canvasView` is a cold, consuming recipe, available from
`<portals/ui_canvas_view.hpp>` or `<portals/ui.hpp>`. It owns the consumer before
mounting, without borrowing an application or starting work. Ordinary `.id()`,
`.width()`, `.height()` and `.setup()` modifiers compose with the recipe. The
`ui::Ref<CanvasView>` first overload publishes its reference only after the whole
subtree mounts successfully. Start the source after successful `ui::mount`.
Discarding a recipe or rolling back a failed mount retires its consumer and
discards its observer without calling it.

The lower-level `Application::canvasView(parent, consumer, options)` preserves
the passed consumer when attachment is rejected. A consumer can attach once,
to one view in the same resource domain. Both paths use the same bounded host
storage and source-close wake registration. Ordinary scheduler queue saturation
cannot discard source closure.

Synchronous `Application::run` supplies its session-owned background pool. A
ready-only host injects its existing `BackgroundExecutor` through application
options and keeps servicing normal application steps while work is pending.
The view does not create an executor or add a media event loop.

`CanvasViewOptions::allowUpscale` defaults to `true`. Set it to `false` to
keep the fitted image at or below one graphics unit per source pixel. A smaller
viewport still reduces the image, preserving its aspect ratio; `center` controls
placement independently. This is useful when a decoder already applies an
application's maximum output dimensions.

The default application limits are 64 attached views and 64 KiB of stream-host
metadata (`ApplicationRasterOptions::max_stream_views` and
`max_stream_metadata_bytes`). The latter bounds registry, capture and active-job
bookkeeping. Channel, wake and view ownership also reserve the resource domain's
metadata quota before construction. A retained accounting pin survives view
retirement until that host storage and any in-flight signal have both been
released. Owning scene snapshots and encoded data use their existing separate
scene/preparation quotas. These are logical ownership limits, not an RSS estimate.

`onFinished` receives an owning terminal observation on the UI thread. It may
request application stop. It is not called after view retirement. The example
uses that callback to stop after the final source image has finished writing.
During a presentation failure, all affected outcomes are saved before observers
run. An observer exception cannot replace that primary failure or prevent the
remaining live observers from being attempted. Ordinary terminal-observer
exceptions outside this error-notification path follow application callback
failure handling.

## Publish immutable images

The source calls `RasterContext::makeBuffer`, fills the RGB24 pixels and seals
the writable resource with `std::move(*buffer).seal()`. It publishes the resulting
`RasterImage` through `FrameProducer::publish`. The caller retains its image
handle; publishing adds a shared immutable lease without copying pixel storage.
The resource domain counts that storage once, including when two views retain
the same image.

To use one image in two views, publish it to two streams in the same domain.
Each stream still has one producer and one consumer; there is no implicit
multicast attachment.

`ACCEPTED` means no waiting publication was replaced. `REPLACED_LATEST` means the
previous unstarted publication released its lease. These results describe channel
admission. They do not acknowledge output or display presentation.

The source never waits for the UI, renderer or terminal in `publish`. A short
synchronized admission section is permitted; the API makes no lock-free
guarantee. Invalid images, foreign domains, closed admission and unavailable wake
capacity reject the new publication without changing the previous latest image.

One preparation may be active, including cancellation until the worker exits.
New publications replace only the waiting latest image. They do not repeatedly
cancel a valid active preparation when the source runs faster than the renderer.
Accepted writer output retains its own immutable resources until output finishes
or the session safely retires.

## Close the source and observe presentation

| Source operation | Retained source cause |
|---|---|
| `finish()` | `EOF_REACHED` |
| `fail(error)` | `SOURCE_FAILED`, with the owning error |
| `cancel()` | `CANCELLED` |
| Destroy an open producer | `SOURCE_ABANDONED` |

The first source close wins. Repeated close returns `ALREADY_CLOSED`; publishing
after closure returns `CLOSED`. Dropping a producer does not mean normal EOF.

Presentation is recorded separately:

| Presentation status | Meaning |
|---|---|
| `DRAINED` | Normal EOF and the final sequence fully written, or zero-frame EOF. |
| `SKIPPED_NOT_ATTACHED` | Normal EOF arrived before attachment. |
| `SKIPPED_NOT_VISIBLE` | The view was hidden, outside its clip or fully covered at EOF. |
| `CANCELLED` | The view was stopped or retired. |
| `FAILED` | The source or presentation failed; the cause and phase are retained. |

Each binding has one terminal presentation decision. `DRAINED` acknowledges a
complete writer commit; it does not acknowledge physical display. EOF while the
last frame is preparing or partially written cannot produce an early drain.

`CanvasView::snapshot().committed_frames` counts distinct source publications
acknowledged after complete writer output. Coalesced sequence gaps count once;
repainting the same sequence adds no frame. Zero-frame EOF, pending partial
output and rejected writes add none. `committed_sequence` remains the last
acknowledged source identity and is not a frame count. Neither field measures
physical display presentation.

Normal EOF before attachment retains the final image within domain limits and
records `SKIPPED_NOT_ATTACHED`. A later single attachment can repaint it without
creating a second terminal decision. Hidden and offscreen views do not wait for
future visibility at EOF. Removing a view closes admission and requests
cancellation without waiting for source-thread or renderer joins.

Source-thread ownership stays with the application. In the complete example the
UI run restores the terminal before the application requests source stop and
joins the source thread. The SDK does not forcibly terminate a blocked decoder
or media process.
