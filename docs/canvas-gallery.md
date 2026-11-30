# Canvas gallery {#canvas-gallery}

[Русская версия](ru/canvas-gallery.md)

`portals_canvas_gallery` combines a cell Canvas, ordinary controls, a static RGB
image and a generated animation in one managed scene. Each image uses its own
`FrameStream` and ready `CanvasView`. The application publishes immutable images;
Portals owns delivery, fitting, clipping, background preparation and terminal
output. The gallery has no media, file or network dependencies.

The gallery installs the standard Modern theme. The focused button has a
contrasting background, so keyboard focus is visible independently of bold fonts.

## Build and run

Build with `PORTALS_BUILD_EXAMPLES=ON`. Add `PORTALS_ENABLE_SIXEL=ON` for graphics
in Windows Terminal, including WSL:

```sh
cmake -S . -B build/gallery -DPORTALS_BUILD_EXAMPLES=ON -DPORTALS_ENABLE_SIXEL=ON
cmake --build build/gallery --config Release --target portals_canvas_gallery
```

Run the executable in the current terminal:

```text
portals_canvas_gallery
portals_canvas_gallery --seconds 5
portals_canvas_gallery --text
portals_canvas_gallery --help
```

`--seconds` accepts 0 through 3600; the default 0 waits for Quit or F10. `--text`
uses only the cell Canvas and ordinary controls and does not probe SIXEL. A build
with the optional renderer disabled uses this mode automatically. Help is
available without a terminal session and does not start the image source.

| Control | Action |
|---|---|
| Tab / Shift+Tab | Move focus forward / backward. |
| Enter | Activate the focused button. |
| Images | Hide or restore both images. |
| Pause | Pause or resume generation without closing the animation stream. |
| Dialog | Open a modal over the scene. |
| Close / Escape | Close the modal and restore the preceding focus. |
| Quit / F10 | Stop the application and restore the terminal. |

The image controls are hidden in text mode. The source generates approximately 30
frames per second and scene output is capped at 25. Output is not a physical
display acknowledgement. Prefer a terminal at least 60 columns wide for the
two image panels.

The gallery temporarily owns terminal modes and an alternate screen. After
resize or font zoom, it retires the session, restores owned modes and negotiates
a fresh graphics grid. The scene and controls are recreated, so their state
resets; this example does not promise uninterrupted animation across a resize.
An explicit duration spans those restarts. Other errors remain errors.

Exit codes: 0 for success or help, 2 for invalid arguments, 1 for terminal,
source, rendering or cleanup failure. Unsupported graphics startup recommends
`--text` rather than guessing cell pixel dimensions.

## Source and ownership

The complete client consists of [native startup](../examples/canvas_gallery/main.cpp),
the [gallery scene](../examples/canvas_gallery/scene.hpp),
the [session restart policy](../examples/canvas_gallery/session.hpp) and the shared
[bounded preparation and diagnostics helper](../examples/frame_stream/support.hpp).
Include all four when comparing client code size.

The static producer publishes once and finishes normally. The animation producer
owns its generated source thread; pause affects generation only. `Application`
owns the scene's input and output loop. After that run restores the terminal,
the host stops and joins its source. UI callbacks retain their own control state
and never borrow the source owner. There is no application-owned frame mailbox,
delivery timer or generation filter.

The [FrameStream guide](frame-stream.md) describes stream admission and completion.
The [SIXEL guide](sixel.md) describes renderer qualification and limitations.
Headless tests exercise controls, partial output, visibility and modal focus;
they do not establish how a particular terminal displays the images.
