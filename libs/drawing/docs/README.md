# Native drawing slice

The optional `portals::drawing` C++23 component provides owning font leases and display lists for measured UTF-8 text, lines and filled rectangles. Output is RGB24 admitted by an existing RasterContext, without a PNG round trip. The first font backend uses only the hash-verified embedded Noto Serif asset (SIL OFL1.1). It does not accept fonts from documents or arbitrary files.

Commands/text are preallocated after SourceBudget admission; Font/Scene aliases retain their final credits. Glyph scratch allocations use the same root and a per-call cap. RasterContext controls output allocation separately; use the same root for aggregate accounting. Cancellation is cooperative between bounded glyphs and scanlines, not interruption inside every native operation. Limits describe admitted/requested capacities and examined pixels, not process RSS or every allocator overhead.

STB truetype is pinned to commit6b5799bae8a1fe3792691ef4b72ae26434c3e799. Its private copy has one allocation-failure guard before scanline pointer arithmetic; debug assertions are disabled in this implementation TU. Allocation denial is captured and the entire result is rejected, never published partially. Source/font inputs are bounded; complex script shaping and arbitrary TeX are outside this slice.

Standalone configure: `cmake -S libs/drawing -B BUILD -DPortals_DIR=SDK/lib/cmake/Portals -DPORTALS_DRAWING_BUILD_TESTS=ON`. Build `portals_drawing_tests` and `portals_drawing_allocation_tests`, then run `ctest --test-dir BUILD -R portals.drawing --output-on-failure`. `PORTALS_DRAWING_ENABLE=OFF` returns before fonts or implementation/test targets are introduced. This library has no CLI side effects; the test driver creates no windows/processes/files.

An external consumer links `portals::drawing` and includes `<portals/drawing.hpp>`. The current thin module links published `portals::core` for existing SourceBudget/RasterContext symbols; it does not claim a standalone core-free allocator implementation.
