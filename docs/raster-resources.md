# Own RGB images and capture Canvas commands {#raster-resources}

[Русская версия](ru/raster-resources.md)

`RasterContext` admits bounded RGB24 storage. `WritableRaster` gives one producer
mutable pixels; `seal` transfers the same allocation into a copyable immutable
`RasterImage`. `Canvas::image` emits an owning image command to an optional host sink.
The default `Application` uses a cell-only sink and returns `UNSUPPORTED` for images.
Opt-in [mixed scenes](mixed-scene.md) capture text and images and use an explicitly
qualified renderer. A physical graphics provider, ready-made views and streaming
delivery are separate extensions.

## Complete host-side capture example

The [complete example](examples/guide_raster.cpp) creates a 2×2 image and captures
its command in a bounded one-command sink. It prints a diagnostic after capture;
it performs no terminal graphics I/O. The explicit 8×16 geometry is a configuration
of this sample host, not a detected terminal font size.

\include guide_raster.cpp

Build target `guide_raster` in the [standalone guide project](examples.md), or
`portals_docs_raster` when building the library tests. Installed consumers link
`portals::core`; no image codec, SIXEL library or media tool is required.

## Allocation, copying and closure

- `makeBuffer` validates positive dimensions, reserves storage and bookkeeping,
  then allocates exact-capacity tight RGB storage with defined zero bytes.
- Fill every pixel before publishing a completed frame. `std::move(buffer).seal()`
  returns a checked result, without pixel allocation or copying. Success empties
  the writable owner and invalidates its mutable views. Failure preserves it.
- For borrowed foreign pixels, `copyRgb({extent, stride, bytes})` synchronously
  copies RGB row bytes into an independent tight image. The input remains borrowed
  only during the call. Padding and extra tail bytes are not read.
- The minimum input length is `(height - 1) * stride + width * 3`, with checked
  arithmetic. The unused padding after the last row need not exist.
- `close` rejects subsequent admission and seal. A synchronous allocation/copy
  admitted before close may finish afterwards. An image already issued remains
  readable after context destruction, with no UI callback or terminal dependency.

Writing through a stale mutable pointer after seal violates the producer contract.
The SDK does not claim to detect such writes. Arbitrary foreign shared owners and
custom deleters cannot be adopted as immutable zero-copy images.

## Limits and identities

`RasterOptions` configures positive caps: 2,073,600 pixels per resident resource,
8 MiB per pixel allocation, 32 MiB retained pixels per domain, 4 MiB logical metadata
and 64 MiB initialization/copy work per operation by default. Large virtual image
sources and viewport tiles are a future interface; these limits describe resident images.

`usage()` includes in-flight reservations. Aliases of one image pay once; the last
alias releases the full allocation. Moving a crop rectangle does not change that
charge. Metadata counts domain and storage objects; allocator/control-block overhead
and application-owned handles, decoder scratch or caches are outside these logical
figures. They are not an RSS measurement. Allocation failures roll back reservations.

Identities have a non-reused domain and resource value. Empty handles have zero
identity. Exhaustion returns an error, never pointer-based identity or wraparound.
Independent allocation/release/close operations are synchronized; moving or destroying
the same context wrapper concurrently with its methods requires caller synchronization.

## Share a document resource budget

The optional shared owner makes `RasterOptions` and `RasterPreparationLimits`
runtime configuration values rather than literal types. Replace existing
`constexpr` configurations or temporary-default expressions with `const` values.

Set `RasterOptions::budget` to the same `SourceBudget` used by a document source
to charge complete pixel allocations and raster bookkeeping to that root.
`RasterImage::budget()` observes the actual root; a null root keeps the independent
raster-domain mode. Existing pixel, resident, metadata and work limits still apply.
The shared root uses byte credits only; source pages, jobs and consumers reserve
their own corresponding dimensions. Changed internal bookkeeping sizes can change
the minimum metadata capacity required by a configuration.

Admission precedes allocation. A cropped command still retains and charges the
complete original image. Closing or destroying the context does not return its
credits while an image, writable buffer, stream or live wake registration still
owns the corresponding storage. Pixel storage is freed before capacity is returned.
The accounting describes requested capacities and conservative bookkeeping
allowances; it does not measure process RSS or application decoder caches.

For encoded preparation, `RasterPreparationLimits::budget` can reserve the complete
encoded, scratch and metadata quota on the same root. That conservative reservation
remains until the final domain or payload alias is released. It covers preparation
storage, including retained ready/pending payloads; writer transaction strings and
native transport buffers retain their separately configured output-capacity limits.

## Coordinate spaces and sink lifetime

`ImagePixelRect` selects original source pixels. `CanvasPixelRect` places them in
widget-local terminal graphics units. The existing Canvas clip remains in cells.
An optional `RasterPaintContext` supplies an owning metric/domain/revision snapshot,
obtained by negotiation or explicit override, without reading terminal input during paint.
Unknown metrics fail; foreign-domain resources fail. No implicit cell/source conversion exists.

Clipping preserves the complete destination/source scaling map and records the visible
intersection separately. Negative destination origins are allowed; negative extents,
out-of-source selections and unrepresentable exclusive ends fail. Empty intersections
emit nothing. `RasterCommand` owns its image, coordinates and stamps; it contains no
terminal byte escape hatch. A retained sink must copy or move the command, never retain
a reference to the submit parameter, Canvas, widget or frame. The opt-in scene collector applies surface translation, ancestor clipping and shared
cell/image ordering.

`PaintContext::rasterPaint()` defaults to null, preserving existing derived sinks.
`RenderCommand` still has only text and fill alternatives. Cell drawing and
`renderFullFrame` retain their existing behavior. Rebuild binary clients after changing
public headers; this is source compatibility, not a stable DLL ABI promise.

See [renderer](render.md), [Canvas and charts](chart.md), and the public
[raster resource](../include/portals/raster.hpp) and
[raster paint](../include/portals/raster_paint.hpp) references for checked results.

[large image viewport](image-viewport.md).
