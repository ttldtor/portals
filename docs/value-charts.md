# Heat maps, horizontal bars and progress rings {#value-charts}

[Русская версия](ru/value-charts.md)

`ChartSurface` prepares three additional terminal-cell presentations: a numeric
heat map, labeled horizontal signed bars and a scalar progress ring. It reuses
the existing prepared `ChartPlot` painter. For model-backed lines, vertical
columns, candles and OHLC, keep using [Chart](chart.md).

Include `<portals/chart_surfaces.hpp>` for the low-level API, or
`<portals/ui_chart_surfaces.hpp>` for the themed recipe. Construct a `ChartSurface` through the
ordinary tree or `ui::chartSurface(options)`. Preparation is explicit:
source spans and names are borrowed synchronously, and the published picture
owns its text and cells. The recipe registers its ChartSurface style identity automatically. A low-level
managed emplacement needs `scene.style(node, {.type = "ChartSurface"})` to opt
into the same theme cascade. No source callback, worker, timer, JavaScript or
external command is started by these components.

## Prepare against the final layout

Use the viewport from `LayoutSnapshot::viewport(node)` inside
`ApplicationScene::prepareViews`. The [complete native example](../examples/value_charts/main.cpp)
decorates the existing `ManagedScene`, delegates its lifecycle hooks and calls
`ManagedScene::run(delegate, terminal)` to preserve managed errors and terminal
restoration. It prepares before the first paint and again after resizing.

`onLayout` notifications arrive after a successful frame; they are not a hook
for preparing the initial picture. A framed recipe sizes its outer Border.
The example explicitly gives its inner content column a viewport policy too.

Build `portals_value_charts`. F3/F4 choose the form, F2 changes theme, Space
pauses the example's data clock, and F10 exits. `--check` requires a nonempty
chart viewport, checks the active theme background, and performs preparation and paint for all three forms at 80×25
and 32×18, without opening a terminal. `--help` describes the remaining options.

## Heat map

A flat row-major view keeps a large source independent of the visible picture:

```cpp
std::array<double, 6> values{0, 1, 2, 3, 4, 5};
HeatMapView source{values, 2, 3};
auto prepared = prepareHeatMap(tree, node, source, viewport, firstRow, firstColumn);
```

Zero stride means `columns`; an explicit stride must be at least `columns`,
and the last logical row must fit the span. Dimensions and stride are checked
without overflowing or scanning hidden cells. First row/column are clamped.
One logical value maps to one visible cell; there is no implicit full-matrix
scan, aggregation or downsampling. Automatic scale uses two bounded passes over
only the visible finite values. NaN and infinity are gaps. `heatLow` and
`heatHigh` define the color endpoints; equal numeric bounds use the midpoint.

## Horizontal bars

```cpp
std::array<ChartBar, 3> values{{{"First", 3}, {"Second", -2}, {"Zero", 0}}};
auto prepared = prepareHorizontalBars(tree, node, values, viewport, first);
```

At most one source row is read per viewport row. Automatic scale includes zero
and visible finite values; fixed scales clip the baseline and endpoints.
Positive and negative colors remain independent. Nonfinite values show `n/a`
with no bar. Labels clip at complete grapheme boundaries, and a separate numeric
column uses three significant digits. Narrow layouts reduce both columns before
allocating the remaining bar area. Tiny layouts retain the bounded bar strip.

`maxLabelBytes` is a total source-byte budget for visible labels and numeric
fields. A visible label above the remaining budget returns `WOULD_BLOCK` before
copying; hidden labels are not inspected. The previous presentation survives
failed staging. The caller retains the complete names for its own details UI.

## Progress ring

```cpp
auto prepared = prepareProgressRing(tree, node, .75, viewport);
```

The input is a finite fraction in `[0,1]`, rather than a category pie chart.
Completion proceeds clockwise from the top. The percentage rounds downward;
only exact completion displays 100%. The ring fits inside the viewport using
the conventional 1:2 terminal-cell aspect. This is a geometric convention, not
font measurement. `ringThickness` controls its relative width. An extent below
three cells uses a horizontal completion strip. Animation remains caller-owned;
the example uses one ordinary UI-scheduler timer for changing its data.

## Ownership, themes and budgets

- `maxPreparedCells` defaults to 262144 complete viewport cells, including clipped
  allocation. The cap is checked before staging. Empty extents do no source work.
- `maxLabelBytes` defaults to 4096 total source bytes; `maxLabelCells` defaults to
  16 and narrows further with the viewport. Bounds are caller-configurable.
- `range` is absent for automatic scale, or finite increasing/equal endpoints.
  Opposite finite extremes do not require a representable full-width difference.
- `widthPolicy` must match the receiving tree and renderer. Unicode chart brushes
  use the existing complete one-cell fallback; `ASCII` remains portable.
- Normal appearance comes from the current theme above manual `background` defaults.
  Labels inherit that foreground and background. Explicit series/heat colors
  remain independent; no terminal-default background rectangle is introduced.
- Preparation runs on UI between frames. Reentrant preparation returns `WOULD_BLOCK`.
  Invalid inputs, allocation failure and staging errors preserve the old picture.
- Paint has no source access or owning allocation. It returns `WOULD_BLOCK` before
  preparation and `INVALID_GEOMETRY` after a size change until preparation succeeds.
  Submitted text remains owned until the enclosing tree frame finishes.

The existing chart modes and their default paint behavior are unchanged.

## Native examples in both themes

![Horizontal bars in dark and light themes](images/value-charts-bars-themes.png)

![Progress rings in dark and light themes](images/value-charts-ring-themes.png)

![Three chart forms at recorded speed](images/value-charts-excerpts.gif)

The excerpts retain the recorded speed and show each form at 32 columns in
both themes. These are native xterm pixels replaying Windows ConPTY output with
its original timestamps, rather than Windows Terminal screenshots. The font
may differ. The native sessions also check 80×25, resize, pause/resume and exit.
