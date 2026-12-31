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
