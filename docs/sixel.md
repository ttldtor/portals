# Display text and SIXEL images {#sixel}

[Русская версия](ru/sixel.md)

The optional `portals::sixel` component prepares RGB images for the
[mixed scene writer](mixed-scene.md). The ordinary cell renderer and core-only
applications do not require this component. There are no image-decoder,
multimedia, network or WebAssembly dependencies.

## Run an illustrated page

Build the library with `PORTALS_ENABLE_SIXEL=ON` and
`PORTALS_BUILD_EXAMPLES=ON`, then run `portals_mixed_graphics` in Windows Terminal.
The example works through either the native Windows or WSL terminal adapter.
It generates its two images in memory and writes text and graphics through one
Portals application session.

```powershell
cmake -S . -B build/sixel -G Ninja -DCMAKE_BUILD_TYPE=Release -DPORTALS_ENABLE_SIXEL=ON -DPORTALS_BUILD_EXAMPLES=ON
cmake --build build/sixel --target portals_mixed_graphics
& ./build/sixel/examples/mixed_graphics/portals_mixed_graphics.exe
```

Use the same CMake commands in WSL and run
`./build/sixel/examples/mixed_graphics/portals_mixed_graphics`.
Windows compilation requires an initialized supported compiler environment.

- `I` hides or restores images; the cell-only replacement removes old graphics.
- `T` hides or restores the text over an image. The image is restored beneath it.
- `R` requests another paint. Unchanged output need not produce terminal bytes.
- `Q`, Escape or F10 closes the example. `--seconds 10` closes automatically.

`--help` describes the limits, exit codes and temporary terminal changes without
opening a session. The example reads no files and uses no network. It owns an
alternate screen and restores owned modes on orderly exit. The first version
uses a frozen graphics snapshot: restart after resizing or zooming. Observed
viewport changes or conflicting geometry reports fail explicitly; unreported
host changes cannot be detected.

## Install and consume the component

`SixelRendererOptions::work_reservation_units` defaults to 1 for exact work
admission on every operation. Sequential providers may opt into reservations up
to 4096 units to reduce accounting overhead. Unused credits temporarily occupy
the same preparation's work budget and are returned before encoded allocation
and on every exit. Independent preparations keep independent work caps; a shared
resident domain does not merge those caps. Cancellation checkpoints remain at
most 4096 logical units apart.

`SixelRendererOptions::staging_chunk_bytes` defaults to 0, retaining two-pass
encoding without intermediate byte storage. A positive block size up to 1 MiB
enables single-pass encoding into at most 64 temporary scratch blocks. For example:

```cpp
SixelRendererOptions options;
options.work_reservation_units = 4096;
options.staging_chunk_bytes = 256 * 1024;
auto renderer = createSixelRenderer(profile, options);
```

This trades scratch memory and allocation records for avoiding a second image
traversal. Node storage, every staging block and the final exact encoded buffer
must fit the existing independent limits simultaneously. Exhausting any limit
returns a typed error; there is no automatic retry with the two-pass mode.
Staging is released before return, including on failure or cancellation. The
returned immutable payload retains only its exact encoded allocation. Concurrent
preparations do not share staging. This mode does not change SIXEL bytes or
guarantee a terminal presentation rate.

The appended option preserves aggregate initializer compatibility. Rebuild the
SDK and its consumers together because the public options structure has grown.

Enable `PORTALS_ENABLE_SIXEL` in the SDK producer. Installed applications use:

```cmake
find_package(Portals CONFIG REQUIRED COMPONENTS sixel)
target_link_libraries(my_reader PRIVATE portals::sixel)
```

Include `<portals/sixel.hpp>` and call `createSixelRenderer` with an explicitly
qualified `RasterWriterProfile`. The returned shared renderer fits
`ApplicationRasterOptions::renderer` or `prepareSceneOutput`. Link core-only
applications to `portals::core`; requesting the `sixel` component from an SDK
built with the option disabled fails at package discovery.

The [complete application source](../examples/mixed_graphics/main.cpp) shows
resource ownership, checked startup, `Canvas::image`, text commands, input and
shutdown. For a background source, use the [FrameStream and ready Canvas-view](frame-stream.md)
layer. Neither example requires FFmpeg or an application-owned terminal writer.

## Stable theme colors

The appended options `exact_colors` (an owned array of sixteen `RgbColor` values)
and `exact_color_count` reserve stable palette registers for important colors:

```cpp
SixelRendererOptions options;
options.exact_colors[0] = RgbColor{46, 52, 64};
options.exact_colors[1] = RgbColor{216, 222, 233};
options.exact_color_count = 2;
auto renderer = createSixelRenderer(profile, options);
```

The renderer copies the options. Only the active prefix participates; a count
above sixteen or duplicate active RGB values returns `INVALID_ARGUMENT`. Zero
active anchors preserves default RGB332 bytes and ignores unused entries.
An exact source RGB match selects its reserved register. Other pixels use a
remaining RGB332 fallback or a closer supplied anchor, using bounded squared
RGB distance. Reserved registers are excluded from RGB332 fallback addressing.

One immutable 256-register palette is built at creation and emitted with every
image. Include all colors of the session's themes before creating the renderer.
Theme changes and image preparation order then leave retained neighboring
images' registers unchanged. Replacing the renderer with a different palette
requires repainting all graphics that share terminal color registers. There is
no per-image adaptive palette or mutable encoder cache. Concurrent preparations
share only immutable palette data.

SIXEL RGB channels are integer percentages from zero to one hundred. Anchors are
rounded to the nearest percentage: exact source matching cannot promise an exact
eight-bit terminal color. For example, `#2e3440` becomes `18;20;25`, approximately
`#2e3340` after percentage conversion, instead of the coarse RGB332 blue bin.
Terminal rounding can leave a difference of about one or two channel values.
See the [Windows Terminal color parser](https://github.com/microsoft/terminal/blob/main/src/terminal/adapter/SixelParser.cpp)
and [DEC SIXEL color selection](https://vt100.net/docs/vt3xx-gp/chapter14.html).

Anchor comparisons are admitted before each bounded six-row column, in both
encoding modes. Work grows with the active count; existing work, scratch,
encoded-byte and cancellation limits still apply. Palette construction uses
fixed-size renderer-owned storage and does not scan an image. Earlier aggregate
initializers remain valid; rebuild SDK and consumers together because the public
options structure is larger.
## Negotiate geometry through the existing owner

`openNativeRasterApplicationTerminal` opens one managed terminal adapter and
returns that owner with `TerminalRasterCapabilities`. It queries primary device
attributes for SIXEL support, CSI 16 t for graphics units per cell, and DECRPM 80
for SIXEL display mode. Query I/O shares the existing bounded input/output
owner. Unrelated keys, paste and mouse input are retained for application reads;
valid late replies remain protocol data.

Require status `PROGRESS`, `sixel`, `units_per_cell` and `screen_origin`
before constructing raster options. Incomplete probes return an owning adapter
with `DEADLINE` or `STOPPED` observations; close it normally. Output and
restoration failures remain typed errors. Explicit overrides skip their
corresponding queries and retain their provenance. They are host declarations,
not evidence of terminal support.

Graphics units differ from physical font pixels. Windows Terminal reports a
SIXEL grid, commonly 10×20 units per cell, while its displayed font can be 8×16
pixels. The library does not substitute `GetCurrentConsoleFontEx` metrics.
The adapter sets DECSDM for screen-origin placement and restores its previous
state on close. Unknown or permanently reset display mode cannot qualify this
path. Screen-origin mode clips at the screen bottom: a partial final sixel band
cannot scroll the surrounding text.

DA1 confirms protocol support only. It does not establish cell-write erasure,
transparent padding or screen-clear semantics. The example explicitly selects
Windows Terminal's behavior profile. Other hosts require their own qualification.
See the primary [DEC SIXEL reference](https://vt100.net/docs/vt3xx-gp/chapter14.html),
[Windows Terminal SIXEL implementation](https://github.com/microsoft/terminal/blob/main/src/terminal/adapter/SixelParser.cpp)
and [reported size handling](https://github.com/microsoft/terminal/blob/main/src/terminal/adapter/adaptDispatch.cpp).

## Encoding, bounds and cancellation

By default, the renderer uses a complete fixed RGB332 palette and nearest-neighbor scaling.
It preserves the original source/destination mapping under clipping. Transparent
left/top padding positions each fragment relative to the screen origin; every
visible image pixel is painted opaquely. Partial sixel bands do not paint their
unused bits. Payloads contain the DCS image envelope, palette and SIXEL data;
cursor positioning, damage repair and output progress belong to `SceneFrameWriter`.

`SixelRendererOptions::max_encoded_extent` defaults to 1920×1080 graphics units,
including the absolute transparent prefix from the screen origin. Larger bounds
can be configured explicitly up to 65535 units per axis, matching the numeric
parameter limit of the target terminal; a small image far down the screen also needs a
large enough encoded extent.
Scratch and exact encoded allocations use the shared `RasterPreparationDomain`;
there is no retained encoder cache. Independent calls may run concurrently.
Preparation charges initialization, sampling, traversal and emitted bytes,
checking cancellation in bounded chunks. High-entropy or large images can exceed
the default work cap even when their dimensions fit; configure a deliberate
preparation policy for that workload.

Allocation, argument, resource, work and cancellation failures publish no partial
payload. Preparation performs no terminal I/O. Successful output flush confirms
accepted bytes and does not establish physical presentation or video FPS.

## Exact source-color transparency

`RasterCommand::transparent_color` (also accepted by `Canvas::image` and
`MixedSliceBuilder::image`) optionally leaves pixels matching that exact source
RGB untouched. Selected source RGB is matched before palette quantization; nearby
and antialiased colors stay colored. Ordinary images remain fully opaque.
Use a writer/renderer profile with `opaque_raster_updates=false`: conservative
cell-row cleanup removes old graphics before keyed replacements, key changes,
scrolling or removal. SIXEL rejects keyed commands under an opaque-update profile.
The caller must paint the desired cell background; this is color-key transparency,
not general alpha composition. Palette registers remain immutable and unchanged.

The complete image clip continues to occlude lower raster operations. Keyed
pixels expose terminal cells; they do not reveal graphics beneath the image.
This explicit knockout policy preserves existing scene occlusion semantics.
