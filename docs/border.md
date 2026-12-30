# Borders and frames {#border-guide}

[Русская версия](ru/border.md) · [Compact primitives](compact-primitives.md) · [Layout](layout.md)

Use `ui::border(child)` or its `ui::frame` alias to place one child inside a decorated boundary. The frame owns the child recipe as part of the scene and clips the child's paint and input to the inner area. Use a plain layout when no boundary is needed.

## A complete application

This gallery is a larger example: it puts plain buttons in five frame patterns and title decorations. Tab moves focus, Enter activates a choice and updates the caption, and F10 exits. `runApp` reports errors and restores the terminal.

![Frame pattern and title decoration gallery](images/frame-styles.png)

\include guide_frame_styles.cpp

Build `guide_frame_styles` in the [standalone guide project](examples.md), or `portals_docs_frame_styles` with `PORTALS_BUILD_TESTS=ON`, then run the executable in a terminal. See [package setup](package.md) for an installed SDK.

## Configure the frame

The example uses `.framed("rounded", "Title").titleDecoration("spaced")` on a button; `.framed(...)` wraps the control, so its action still belongs to the button. `FrameOptions` defaults to `FramePattern::SINGLE`, all four sides, an empty title, START title alignment and `TitleDecoration::NONE`. Supported built-in patterns are single, rounded, double, heavy and ASCII; title decorations are none, spaced, square, angle, round and profile. Custom frame glyphs and title ends are configured through owning `FrameOptions`, not ordinary PSS. The title does not increase intrinsic width; only a whole-grapheme prefix fitting the top edge is shown.

`BorderOptions::glyphs` defaults to Unicode with ASCII fallback when a glyph is not one cell under the receiving width policy; ASCII can be requested explicitly. `maxPaintCells` defaults to 16384 and must be positive. A cap exceeded by the allocated perimeter returns `WOULD_BLOCK` even when partially clipped. `maxTitleBytes` defaults to 4096; invalid title or decoration text is rejected. A frame with empty allocation paints nothing; very small allocations collapse edges and may have no inner content. The frame does not fill the inner content.

The scene owns the `Border`; an observing `ui::Ref<Border>` can be published with `.reference(ref)`. The frame has no independent action: contained controls keep their own focus, keyboard and mouse behavior. Loaded scenes register `Border` as a container with ordinary children; use a named `scene.get<Border>(...)` for an observing reference. See [scene resources](scene-loading-guide.md) and [frame configuration](controls.md#control-frames).

## Styling reference {#border-styling-reference}

The natural selector is `Border`. It paints normal, focused and disabled, with disabled first. A rule without state applies to all variants; `:selected`, `:header` and `:caret` are not painted. Constructor `ControlStyle` is the manual base: terminal colors, normal text, bold focus and italic disabled; theme and PSS override individual fields. The frame does not pass its style to its child.

Common `foreground`/`background` use `#RRGGBB`; `bold`, `italic`, `underline` use `true` or `false`. For independent line, title and title-end appearance, combine each of these five names with `frame-line-`, `frame-title-` or `frame-ends-`; omitted part attributes fall back to the resolved common style. `glyph-profile` defaults to `default` and `glyph-fallback` to `unicode`; explicit custom glyphs take precedence. PSS does not set the pattern, sides or title text. Accepted profiles, fallback rules and all part properties are in [the frame styling reference](compact-primitives.md#primitives-styling-reference).

```pss
Border { frame-line-foreground: #7d8797; frame-title-foreground: #f2c879; }
Border:focused { frame-ends-bold: true; }
```

Runtime PSS also accepts `width` and `height` as nonnegative cells, `auto`, `fit-content` or `flex(positive weight)`, and `min-width`, `max-width`, `min-height`, `max-height` as nonnegative cell bounds. Size selectors cannot include state or `:read-only`; conflicting bounds reject the update. Compile-time PSS supports `min-width` among these size properties. See [layout](layout.md) and [cascade](styling-guide.md).

See `portals::Border`, `BorderOptions`, `FrameOptions`, `ui::border`, and `ui::frame` for exact signatures.

## Perimeter progress

![Dark and light, 32 columns](images/perimeter-progress-realtime-themes.png)

![Animation and resizing](images/perimeter-progress-realtime.gif)

These are real xterm pixels replaying captured Portals VT output; they are not Windows Terminal screenshots. The GIF uses the recorded wall-clock tempo.

The [native perimeter example](../examples/perimeter_progress/main.cpp) animates an existing rounded frame without replacing its content. Build only `portals_perimeter_progress`; run with `--theme dark` or `--theme light`. `--help` opens no terminal. `--seconds 20` makes a bounded unattended session. F2 changes theme, Space pauses, F5 restarts determinate progress, F6 selects unknown duration, F7 fails, F8 cancels and F10 exits.

`FrameOptions::progress` accepts a `ProgressState`. Its default `HIDDEN` preserves ordinary frame painting. Between frames, publish through `setBorderProgress(tree, borderNode, state)`; an equal state requests no redraw. Rejected state or tree-boundary checks preserve the previous presentation. This is display state, not a task executor or cancellation mechanism.

The clockwise path starts at the top-left, continues right, down, left and up. Rounded/custom/ASCII glyphs, title decoration, clipping, exclusions, child geometry and focus behavior remain unchanged. The geometric path retains gaps for title text, exclusions and absent sides. One-row/one-column allocations visit each cell only once. The existing perimeter paint cap still applies before submission.

Filled cells use the resolved line appearance with bold emphasis by default. An optional owning `progressStyle` supplies the filled-cell style; choose its colors from the application's palette, and leave the background unset to inherit the resolved frame-line background. Title text and its ends retain their own styles.

All fractions are finite and in [0,1]; the indeterminate segment must be positive. `SUCCEEDED` fills the path; `FAILED` and `CANCELLED` retain the completed fraction. An indeterminate segment wraps around the path, covering at least one cell. `progressPhase(elapsed, period)` computes the phase without reading a clock and rejects negative elapsed time or a nonpositive period. The shared helper accepts paths through 2^53 cells; larger paths select no cells.

Drive animation through the existing application scheduler and close its UI scope before captured state retires, as the example does. No widget-owned timer, thread, JavaScript runtime or screen takeover is introduced. Stop scheduling when paused or terminal; hidden controls should not be animated by an application timer.

`--check` prepares and closes the selected theme and keyboard bindings without opening a terminal; it does not replace viewport checks.

If a theme already makes the line bold, supply a contrasting palette foreground in `progressStyle` so completion remains distinguishable.

### One-cell pacing

Use [progress_animation.hpp](../include/portals/progress_animation.hpp) for a length-aware update interval and one-cell phase steps. progressPerimeterCells counts the current geometric allocation; progressAnimationInterval combines its length with an explicit preferred revolution and rate limits. advanceProgressPhase takes one step per delivered update, preserving normalized position when the path changes.

The helper creates no timer. Schedule the next callback from the current scheduler time, not an expired deadline: a delayed terminal slows the motion instead of triggering catch-up jumps. Invalid or unavailable geometry should wait for a completed layout before stepping. Authoritative determinate values remain unchanged; a real work-completion jump must not be hidden by presentation smoothing.

The example permits 60 rendering FPS and requests 17–31 ms updates (33..60 FPS policy before integer rounding and host latency). On the checked Windows host, the visible step was one cell with typical intervals around31ms; narrow-window p95 was about46ms. These are observations, not a guarantee of60 physically distinct frames per second.

This GIF uses the recorded wall-clock tempo. It is derived at50FPS from60FPS native xterm pixel captures of timed ConPTY output; frame delays are not extended for demonstration.

Keep the application render-rate cap at least as high as the chosen animation policy. A slower renderer or terminal may coalesce updates; one cell per callback does not guarantee a separate physical display frame.
