# Draw prices, OHLC bars and volume

For a numeric heat map, horizontal labeled bars or a scalar progress ring, see
[value charts](value-charts.md). These reuse the same prepared plot painter.

[Russian version](ru/chart.md)

`Chart<T>` projects a bounded range of an immutable model into a plot. Use a line for closing values, candles or OHLC bars for open/high/low/close, and zero-based bars for volume or signed measurements. Navigation and application commands belong to surrounding controls.

![Market desk in Nord: price with moving averages, volume and RSI](images/chart-market-dark.gif)

![The same market desk in Latte](images/chart-market-light.gif)

The financial desk is designed for at least 110 columns by 40 rows. It shows the last 32 of 160 synthetic 15-minute buckets. One immutable model supplies price, volume, ready SMA20/SMA100 values and Wilder RSI(14); each view reads only its visible range. The small fixture computes its finite history before publishing a snapshot. Production providers should prepare long histories and perform I/O outside UI before publishing ready data.

**Next snapshot** / F2 publishes another synthetic scenario to the same model. Themes selects Nord or Latte, F10 closes the application. The price scale is 100..114, volume 0..120 and RSI 0..100. Labels and illustrative times are composed around the plots; this example does not implement an exchange calendar or a live market feed. Gold and purple identify the moving averages, and volume colors follow their price candle, independently of volume's positive value.

The rendering/layout reference is the [alphai-tui chart example](https://github.com/makeev/alphai-tui#4-chart-candles-averages-volume-rsi). Portals uses its existing cell renderer and requires no graphics protocol or Nerd Font for the half blocks and Braille glyphs.

<details>
<summary>Complete runnable program</summary>

\include guide_chart.cpp

</details>

Build target `guide_chart` with the [standalone guide project](examples.md). It links `portals::core`. The complete provider, callbacks, error propagation and theme selector are in [guide_chart.cpp](examples/guide_chart.cpp); no capture code is needed in an application.

## Compare brush profiles

The separate [guide_chart_styles.cpp](examples/guide_chart_styles.cpp) compares all built-in profiles, an explicit custom profile, OHLC and bars. It uses CELL precision so decorative glyphs remain visible. Build target `guide_chart_styles`; the six-panel catalogue needs at least 100 columns by 48 rows.

![Brush profiles in Nord](images/chart-styles-dark.gif)

![Brush profiles in Latte](images/chart-styles-light.gif)

<details>
<summary>Complete style catalogue</summary>

\include guide_chart_styles.cpp

</details>

## Subcell precision and model projections

`ChartOptions::resolution = ChartResolution::SUBCELL` selects half-row candle/bar geometry (`█`, `▀`, `▄`; thin partial wicks) and Braille lines at 2 by 4 dots per cell. The default `CELL` preserves the previous whole-cell rendering. Subcell glyphs are used with built-in narrow Unicode profiles. ASCII, custom profiles and ambiguous-wide policies retain their exact cell brushes. Primary OHLC stems/ticks also keep cell geometry; their additional line traces can still use Braille.

Add `ChartTrace<T>` entries to `ui::ChartConfig<T>::traces`. Each projector reads an already prepared optional value from the same row; for example `{&Quote::sma20, averageStyle}`. An empty projector is invalid, nullopt or a nonfinite result breaks that trace, and finite traces contribute to automatic Y scale. An explicit `y_range` governs the primary and all traces together.

`ChartConfig<T>::color` optionally projects a `CellStyle` for the primary sample. The volume example uses it to retain candle direction colors without making volumes negative or changing their scale. For line segments, the right endpoint supplies the style. Additional traces use their own styles.

Projectors run during preparation only. Captured references remain the application's responsibility. Prepared glyphs, values and styles are owned; paint performs no model access, indicator calculation or allocation. Failed projection, validation or allocation preserves the previous presentation. This guarantee covers preparation. Construction and by-value container transfers are not covered by a blanket allocation-failure guarantee: MSVC iterator-debug builds can allocate in noexcept vector transfers and terminate on failure. Candle body cells and primary Braille line cells take priority over additional traces. A terminal cell has one glyph and foreground: if traces intersect, the later trace replaces that complete cell; their individual dots cannot retain different colors in one cell.

The optional plot is bounded by `max_prepared_cells` (default 262144): viewport width times height times primary-plus-trace count must fit this positive configurable budget. This bounds cell records and raster work, not model history, custom brush byte length or the work done by user projectors. Only charts using extra projections allocate their projector storage; other controls gain no fields. Unused ordinary CELL charts do not allocate a prepared subcell plot.

## Plot modes and scale

| `ChartMode` | Meaning | Automatic Y range |
|---|---|---|
| `LINE` (default) | Connect consecutive valid closes; missing records break the line | Visible close values |
| `CANDLES` | High-low wick and filled open-close body; a flat body is a doji | Visible high and low |
| `BARS` | Fill from zero to close; color follows the sign of close | Visible closes and zero; high/low do not enlarge this scale |
| `OHLC` | High-low stem, open tick to its left, close tick to its right | Visible high and low |

`column_width` defaults to one cell. It is the body width for bars/candles and the point spacing for lines. OHLC uses at least three cells so open and close remain distinct. Its center is `(effective_width - 1) / 2` rounded down; a partially visible final bucket retains that center. Positive widths are required.

`candle_gap` retains its existing name and adds empty cells between every non-line bucket. Lines ignore the gap. Defaults preserve the existing one-cell line/candle rendering. Data is never stretched or downsampled implicitly: choose spacing and aggregate the model into domain buckets explicitly.

An explicit finite `y_range` overrides automatic scaling. Equal endpoints center values. Values and segments are clipped in logical space before integer conversion. OHLC open/close ticks outside the range disappear independently; they are not moved onto a boundary. Empty plots clear their background.

## Styling reference {#chart-styling-reference}

| Setting | Default / effect | Configuration surface |
|---|---|---|
| `background` | Plot background; a resolved normal `Chart` style takes precedence | C++ and PSS `background` |
| `line` | `#50b4f0`, isolated points and line segments | C++ `CellStyle` |
| `rising` | `#3cc878`, close >= open; nonnegative bars | C++ `CellStyle` |
| `falling` | `#e65a5a`, close < open; negative bars | C++ `CellStyle` |
| `glyph_set` | `ASCII`; complete built-in brush set | C++; settings/resource `chartGlyphSet` |
| `brushes` | Null: use `glyph_set`; otherwise an owning custom profile | C++ |
| `column_width` | 1; body width / line point spacing | C++ |
| `candle_gap` | 0; spacing for all non-line modes | C++; settings/resource `candleGap` |
| `y_range` | Automatic visible-only scale | C++; settings/resource `yRange` |
| `mode` | `LINE` | C++; settings/resource `mode` |
| `width_policy` | Normal text-width policy, matching the frame renderer | C++ |
| `resolution` | `CELL`; opt into half-row/Braille with `SUBCELL` | C++ |
| `max_prepared_cells` | 262144; positive plot preparation budget | C++ |
| `ChartConfig<T>::traces` | Empty; additional line projections and styles | C++ named config |
| `ChartConfig<T>::color` | Empty; otherwise primary style from each row | C++ named config |

The series styles support foreground, background, bold, italic and underline. An unset series background inherits the resolved plot background. PSS normal foreground and emphasis do not replace series brushes: set `line`, `rising` and `falling` explicitly. There are no separate PSS parts for wick/body/ticks.

```pss
Chart { background: #102030; }
```

All built-in profiles are shown above:

| `ChartGlyphSet` | Point / stem / body / doji / OHLC tick |
|---|---|
| `ASCII` (default) | `*` / `\|` / `#` / `#` / `-` |
| `BOX_DRAWING` | `*` / `│` / `█` / `━` / `─` |
| `BLOCKS` | `*` / `┃` / `▓` / `━` / `━` |

Built-in Unicode sets fall back together to ASCII under an ambiguous-wide policy. No Nerd Font is required. Actual glyph shape depends on the terminal font.

For custom profiles, create a `std::shared_ptr<const ChartBrushes>` and assign `line`, `wick`, `body`, `doji` and `tick`. Every member must be one grapheme occupying exactly one cell under the captured width policy; empty, multi-grapheme and two-cell brushes fail preparation with `INVALID_ARGUMENT`. Custom profiles are validated literally, without silent substitution. `glyph_set` is still a valid enum, but its brushes are overridden.

The chart retains the profile and copies validated glyphs into its prepared presentation. A mutable alias must not modify it concurrently with preparation. Changes made between preparations do not change an already prepared frame; invalid preparation preserves the previous frame. Paint never reads the profile or the model. Ordinary controls gain no profile storage; only a chart holds the optional profile handle.

<details>
<summary>API reference and constraints</summary>

`Canvas` emits clipped widget-local cells during a retained widget's `paint`.
`Chart<T>` is a retained widget: prepare it between frames, then use the normal
`WidgetTree` layout/paint and renderer path. Neither component owns terminal I/O
or a frame loop. See [model](model.md), [widget tree](widget-tree.md),
[renderer](render.md), and [scheduler](scheduler.md).

**One provider, two views**

A table and chart use independent range consumers of the **same** `Model<T>`.
Capture one [model pin](glossary.md#glossary-model-pin), an immutable
`ModelFrame<T>` with data and availability, after scheduler dispatch and pass it
to both preparations.

The accessor borrows a typed immutable row, returning an optional `Ohlc`
presentation value containing open, high, low and close prices. A custom record can expose its OHLC member without copying
its business model. The retained range and frame keep provider storage alive.
Accessors run only during preparation and must not retain row borrows, mutate the
tree/model, block, or perform I/O. Getter reads use `tree.read`; all view mutation,
preparation and destruction belong to the UI owner.

`prepareChart(..., viewport, first)` requests consecutive domain records from `first`.
The count is the ceiling of viewport width divided by the configured stride:
`column_width` for lines, effective bucket width plus `candle_gap` otherwise.
It never exceeds viewport width, never scans the full model, and never skips records.
Zero-width or zero-height windows read no rows. The model range budget remains authoritative.
Providers aggregate finer-grained history before publication.

A chart bound to `StyleEngine` uses the resolved normal style for its plot
background. Line and candle brushes inherit that background unless their own
`CellStyle::background` is explicit. Their foreground colors remain independent,
preserving rising/falling meaning across theme changes. Without a theme, the
same inheritance uses `ChartOptions::background`. Theme replacement repaints
the prepared chart without rereading the model.

Pending reads return one `ModelRequest<T>` for caller dispatch. Complete it with
an immutable same-revision provider result, dispatch the scheduler, pin again,
and prepare. Pending/failed data paint a blank background and are distinguishable
through `rangeState()`. New publication cancels stale work through the existing
Model contract. Removing a chart cancels its outstanding request; no worker is
joined. Failed preparation preserves the prior presentation. A foreign pin is
rejected before provider reads or accessor calls.

**Domain aggregation precedes display coalescing**

Feed **every ordered tick** into the producer-owned `OhlcBucket`. Its constant-size
state preserves first open, maximum high, minimum low and last close. `add`
returns false for NaN/infinity without changing the aggregate. The application
owns tick ordering, bucket boundaries, history retention and rejected-tick policy.
Call `reset()` only when starting the next domain bucket.

Publish immutable snapshots of that aggregate; do not put raw ticks in a
replace-latest display queue. `Model::publisher()` currently uses rejecting
publication. Keep one application-owned pending snapshot between the existing
Scheduler display ingress and the Model queue. Both the ingress callback and
retry step execute on UI; producer threads only publish through the ingress publisher.

Disconnect the ingress before destroying its borrowed pending slot. The scope
outlives the connection. Snapshots must arrive in increasing revision order and
include prior domain contributions. This wiring uses one extra owning pointer,
not a second unbounded queue or a new model. A producer may fill a queue slot
between dispatch and forwarding; retaining the pointer makes that race retryable.
Only successful queue admission clears the slot. The application must handle
ingress publication errors and non-backpressure forwarding errors explicitly.

The caller gates painting with its existing monotonic-clock frame deadline,
independently of tick rate, and services control/data between frames. Forwarded
Model publications apply during subsequent scheduler dispatch, not at admission.
Queue acceptance alone does not mean that the model applied a revision; inspect
the pin or `Model::lastError()`. Do not busy-loop retry inside a callback.

**Coordinates, gaps and paint**

Logical Y grows upward; cell Y grows downward. Automatic Y scale reads only
prepared valid samples (close for line, high/low for candles). An explicit finite
`ChartRange` overrides it. The maximum maps to row zero and minimum to the last
row, with nearest-cell rounding. Equal bounds center samples vertically. Single
points remain visible. Scaling handles subnormal values and opposite finite
double extremes without converting a nonfinite coordinate to an integer.

An absent accessor result, any nonfinite OHLC field, or invalid OHLC ordering
(`low <= open/close <= high`) is a gap. Consecutive valid closes connect; gaps
break the line. Finite points outside an explicit Y window remain part of their
segment: logical clipping retains crossings before cell conversion. Candles
clip their high-low wick and open-close body separately. An entirely offscreen
segment/candle emits no data cells. Empty data only clears the background.

The line brush is `*`; the default ASCII candle wick is `|` and its body is `#`.
The `BOX_DRAWING` set uses a horizontal doji whenever open and close map to the
same screen row, including values made indistinguishable by rounding or clipping.
`ChartOptions` selects mode, explicit/automatic scale, background, line, rising
and falling styles, width policy, and candle glyph set. Both candle directions work without color
through body/wick geometry; provide styles suited to the target terminal. A
resized chart must be prepared with its final local viewport before painting;
a mismatch returns `INVALID_GEOMETRY`.

For custom widget paint, `Canvas(context, clip)` draws styled spaces (usually a
background color). Pass an optional one-cell `GraphemeText` brush to draw glyphs.
The brush must remain unchanged through rendering of the enclosing tree frame;
Canvas does not own it. Points are clipped, and lines use inclusive dominant-axis
DDA with ties rounded away from zero. The line iterates only clipped dominant-axis
coordinates even for INT32_MIN/MAX endpoints. The frame sink still applies
surface translation and ancestor clipping. Errors propagate, and the caller must
discard partial commands when painting fails.

No indicators, exchange connection, automatic time-bucketing, resampling,
interactive chart navigation, axis labels or standalone application runner are
provided by this component.

**Reusing completed pages during navigation**

Chart preparation can reuse its retained immutable completion snapshot for a new
consecutive interval under the current model pin's revision, row count and read
budget. Providers may prefetch a bounded page around an exact request. Only the
current interval is sampled; paint performs no cache reads. A miss remains pending,
and failed provider reads cannot fall back to older ready data. This does not
merge consumer results or change `ModelFrame::read` base-snapshot semantics.

</details>

[RGB resources and optional image commands](raster-resources.md).
