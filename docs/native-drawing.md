# Native drawing and embedded fonts {#native-drawing}

[Русская версия](ru/native-drawing.md) · [SIXEL transport](sixel.md)

The optional portals::drawing C++23 static target creates measured UTF-8 text,
lines and filled rectangles as an owning display list. Scene::render produces
an admitted RGB24 RasterImage directly, without encoding and decoding an image.
SIXEL remains a separate transport; math and diagram semantics belong to consumers.

Enable PORTALS_ENABLE_DRAWING=ON in the root build. The default OFF excludes
the implementation, font resource and drawing tests. The installed SDK exposes
the drawing component through find_package(Portals CONFIG REQUIRED COMPONENTS drawing)
and the portals::drawing target. The standalone libs/drawing build also installs
a PortalsDrawing package for development against a coherent base SDK.

The backend accepts only hash-verified embedded Noto Serif Regular, Noto Sans
Regular and Noto Sans Mono Regular faces under the SIL Open Font License.
Choose `Font::builtinSerif`, `Font::builtinSans` or `Font::builtinMono`; the existing
Serif factory is unchanged. Mono has fixed-pitch advances, while Serif and Sans are
proportional. Each face is measured and rasterized using its own metrics.
Missing glyphs return `UNSUPPORTED_GLYPH` without selecting another face.
This selects graphics fonts only; it does not change or detect a terminal font. It never parses document-supplied fonts or launches
external tools. Complex shaping is outside this initial slice.

Font and Scene copies retain their admitted owners. Builder copies borrowed text
before returning; finishing transfers its immutable command owner. Font measurement
and rendering use the same glyph metrics, baseline and kerning. Bounds include ink
overhang so consumers can avoid clipping superscripts and negative bearings.

Supply the same SourceBudget to font/command creation and RasterContext for an
aggregate limit. Command, text, coordinate, scratch and pixel-work caps are explicit.
RasterContext separately admits output storage; aliases retain the full credit.
Cancellation is cooperative at bounded glyph/scanline boundaries. Failed renders
never publish partially initialized images. Limits describe logical admission,
not process RSS.

Focused targets are portals_drawing_tests and portals_drawing_allocation_tests;
they cover owner lifetime, metrics, clipping, pre-raster work rejection and native
allocation failures. The [component guide](https://github.com/ttldtor/portals/blob/main/libs/drawing/docs/README.md) has
standalone build instructions and backend provenance.
