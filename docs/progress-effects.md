# Procedural progress effects

`ProgressEffect` is an owning prepared native surface. You can use it inside an
existing application with `ui::progressEffect`, then provide the final viewport,
progress and deterministic frame to `prepareProgressEffect`. It does not start a
clock, timer, thread, download or other work. Animation uses the application's
existing scheduler; paint only submits already owned one-cell glyphs.

```cpp
ui::Ref<ProgressEffect> artwork;
auto recipe = ui::progressEffect(artwork).height(2);
// Mount recipe through the existing ManagedScene, then use its final layout viewport.
ProgressEffectState state;
state.progress = {ProgressMode::DETERMINATE, .5};
state.frame = 45;
auto result = prepareProgressEffect(app.tree(), artwork.node(),
                                   ProgressEffectPreset::TOY_SLEIGH, state, viewport);
```

A frame is a thirty-hertz reference tick supplied explicitly by the application.
The counter is unsigned; native behavior deliberately does not emulate JavaScript's
signed bitwise wrap after two billion ticks. Completion is an independent finite
settling phase from zero to one. The application owns the authoritative value and
state: determinate/failed/cancelled use `value`, indeterminate uses `phase`, success
uses one, and hidden clears the artwork. Terminal states and reduced motion freeze
the reference tick. They never complete or cancel application work.

Preparation validates every fraction and the complete resource policy. Its default
area cap is 16,384 cells; zero extents prepare an empty presentation in constant
work. Failed allocation, invalid data or reentrant preparation preserves the previous
complete frame. Prepare outside a tree frame and again after resizing. Paint checks
that the prepared extent matches the final allocation and performs no owning
allocation. Prepared glyphs remain alive until their enclosing tree frame finishes.

Use two rows for Toy artwork. Its entire reference dot plane is mapped into a
smaller viewport; details and colors merge in very small allocations. Single-row
animal figures preserve their minimum body shape and clip safely when less space
is available. A Unicode glyph whose measured width differs from one cell gets an
ASCII substitute. Explicit ASCII also works; braille becomes a density character,
so it preserves bounds rather than claiming identical artwork.

The recipe sets the style identity so foreground/background follow the active
theme without preparing the data again. Red/yellow/green/blue semantic accents
adapt to background luminance; `ProgressEffectOptions` provides explicit color
overrides. The surface adds no opaque panel of its own.

The procedural artwork is adapted from the pinned MIT-licensed cli-kit source;
the required notice is shipped with the SDK. Progress timing and ownership belong
to the native C++ component, without a JavaScript runtime.

## LoadingState family

`smooth`, `fade`, `water`, `bricks`, `snake`, `train`, `domino`, `zip`, `mow`, `lights`, `fuse`, `almost`, `pacman`, `classic`, `pong`, `decode`, `fish`, `hearts`, `barcode`, `battery`, `disco`, `bowling`, `popcorn`, `volume`.

Each variant keeps its own procedural behavior and completion cues. The train repeats carriages beyond the reference backing string so a wide allocation is filled completely. Popcorn uses two bounded in-place sorts instead of quadratic rank lookup; its deterministic order is unchanged.

## Animal family

`bunny`, `worm`, `frog`, `lizard`, `spider`, `ducks`, `snail`, `bat`, `mouse`, `crab`.

## BloodBar family

`pulse`, `drip`, `donor`, `stitch`, `vein`, `vials`.

## Toy family

`jinglebells`, `sleigh`, `toytrain`, `trees`, `candycane`, `snowfall`, `slinky`, `reindeer`, `fidget`, `presents`.

## Native gallery

Build the `portals_progress_effect_gallery` example with `PORTALS_BUILD_EXAMPLES=ON`.
It uses the ordinary managed application, existing scheduler and one visible
prepared surface. It starts no work and accesses no files or network.

```powershell
.\portals_progress_effect_gallery.exe --theme dark
.\portals_progress_effect_gallery.exe --theme light --mode 46 --progress 0.55
.\portals_progress_effect_gallery.exe --theme dark --mode 46 --reduced-motion
.\portals_progress_effect_gallery.exe --help
```

F3/F4 select the previous/next effect; F2 changes theme. Space pauses or resumes;
F5 cycles running, success, failure and cancellation. F10 exits. `--ascii` requests
the portable glyph fallback; `--seconds N` closes after a bounded demonstration.
`--progress` fixes the authoritative value, while `--mode` chooses ordinal 0–49
in the family order above. `--check` performs preparation checks without opening
a terminal. `--help` describes all defaults, limits and exit codes.

### Recorded examples

| Family at 32 columns | Dark | Light |
|---|---|---|
| LoadingState.water | ![Water, dark](images/progress-effects/water-dark-narrow.gif) | ![Water, light](images/progress-effects/water-light-narrow.gif) |
| Animal.ducks | ![Ducks, dark](images/progress-effects/ducks-dark-narrow.gif) | ![Ducks, light](images/progress-effects/ducks-light-narrow.gif) |
| BloodBar.pulse | ![Pulse, dark](images/progress-effects/pulse-dark-narrow.gif) | ![Pulse, light](images/progress-effects/pulse-light-narrow.gif) |
| Toy.slinky | ![Slinky, dark](images/progress-effects/slinky-dark-narrow.gif) | ![Slinky, light](images/progress-effects/slinky-light-narrow.gif) |

Full catalogs: [dark, 80 columns](images/progress-effects/catalog-dark-wide.png),
[light, 80 columns](images/progress-effects/catalog-light-wide.png),
[dark, 32 columns](images/progress-effects/catalog-dark-narrow.png),
[light, 32 columns](images/progress-effects/catalog-light-narrow.png).

These are cropped native pixels from xterm replaying captured Windows ConPTY
output with its original timestamps, rather than a physical Windows Terminal
capture. The terminal font may differ. GIF excerpts retain recorded speed:
1.6 seconds, 32 frames at 20 fps. Catalog sheets collect all fifty captured effects;
they are not hand-drawn previews. The sessions exercise 80×25 and 32×18, resize,
pause/resume and orderly exit. Paused, terminal and reduced-motion states produce
no idle output. Tiny bounds, Unicode/ASCII fallback, theme changes, allocation
failure and allocation-free paint are covered separately by native unit tests.

The fifty presets form four complete families from the pinned reference;
other cli-kit families remain outside this API. This is native adaptation with
explicit resource and timing contracts, not a promise of browser-rendering parity.

## Gallery cycle and restart

The gallery starts at zero, fills for nine seconds, then plays the full 1.5-second completion phase at 100%. It enters Succeeded automatically and holds without idle repainting. F6 restarts; F3/F4 select another effect and restart it. Space pauses or resumes the current phase. F5 still cycles the explicit states; returning to Running starts a new cycle. A fixed `--progress` keeps its supplied fraction and animates until stopped; `--reduced-motion` keeps the reference frame at zero.

Press F7 to show or hide cumulative progress along the outer frame. It fills clockwise, holds the full outline at 100%, and restarts with the effect. Pause freezes both displays. The frame option starts off; pass `--frame-progress` to enable it at launch. A fixed `--progress` uses the same fraction for the frame and the effect.
