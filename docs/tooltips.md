# Tooltips {#tooltip-guide}

[Русская версия](ru/tooltips.md) · [Controls](controls.md) · [Dialogs](dialogs.md)

Attach `.tooltip("...")` to an ordinary recipe to explain a control when the
pointer rests over it or it receives keyboard focus. The scene supplies the
existing overlay host automatically; application code does not manage a timer
or a layer.

```cpp
auto scene = ui::scene(ui::button("Save").tooltip("Write changes to disk"));
```

## Complete program

\include guide_tooltip.cpp

[Download the complete source](examples/guide_tooltip.cpp).

Build `portals_docs_tooltip` with tests enabled and run it in a terminal.
Tab moves focus between actions; hover or focus Save for 500 milliseconds to
read its Unicode hint. Export uses a 750 ms delay and a 28-cell wrapping panel.
Themes opens the standard Nord/Latte selector; F10 closes the application.
The [example target](../examples/tooltip/main.cpp), `portals_tooltip_example`,
includes the same complete source.

## Timing and placement

`TooltipOptions` defaults to `delay = std::chrono::milliseconds(500)` and
`maximumWidth = 40` terminal cells, including the frame. Supply options as the
second modifier argument. Delay must be nonnegative and width positive.

A tooltip preserves its anchor's existing focus policy. Labels and buttons without
an action binding respond to hover only. Add the usual application action to a
button when it should also participate in keyboard focus.

Focus and hover share one delay. Adding hover while an already focused control
waits does not restart it; moving away keeps the hint visible while focus
remains. Losing both conditions cancels it. Hiding, disabling or removing the
anchor, removing its host, or closing the scene cancels pending/displayed hints.
The text is owned by the scene and follows the anchor's lifetime.

The passive, nonmodal panel appears below its anchor, prefers above when space
below is insufficient, and stays clipped within the host. Existing dialog
preparation recomputes its anchor after layout and resize. It takes no keyboard
focus, offers no interactive content, and lets pointer input reach underlying
controls. Text uses the scene's complete Unicode width policy and wraps at whole
grapheme boundaries. Markup, links and expressions remain plain text. The default
frame uses ASCII decoration independently of terminal fonts.

## Styles and loaded scenes

Use the natural `Tooltip` selector with the existing theme and PSS layers:

```cpp
scene | ui::style("Tooltip { foreground: #ffffff; background: #303050; }");
```

A loaded ordinary control accepts the owning string property `tooltip`:

```text
VBox {
  Button#save { text="Save" tooltip="Write your changes to disk" }
}
```

The loaded property uses the same 500 ms / 40 cell defaults. Bind application
actions through the ordinary Ref or loaded identifier. A dedicated tooltip Ref
is unnecessary because the hint has no independent input or mutable state API.

## Low-level binding and errors

For a manually built managed tree, register the existing `OverlayHost` first,
then call `scene.tooltip(anchor, text, options)`. It returns the existing typed
`ManagedError`. Invalid options, invalid UTF-8, a missing host or a duplicate
nonempty attachment fail without replacing a valid attachment. Allocation and
host-layer limits use the existing `NO_MEMORY` and `NODE_LIMIT` errors. Empty
text is a checked no-op; in a cold recipe it replaces an earlier attachment.

Owning recipe construction can throw on allocation like other modifiers.
Mounting remains transactional, including auxiliary layers. Timer admission and
later overlay activation errors use the normal scene preparation/input error
path. No tooltip registration or timer exists in scenes that do not use this
feature. Native hover tracking is requested only for scenes with tooltips and
respects the application's mouse-reporting opt-out.

A first tooltip attached after native input has started requests any-event tracking
through the existing control writer. Pending output completes in order. This
request preserves SGR cell/pixel encoding, held-button capture and the configured
input-decoder limits; partial CSI and paste input is unchanged. Optional precise
coordinates remain available. The selected tracking mode stays enabled until
normal terminal restoration. Custom terminal adapters manage their own input
modes: default acceptance performs no I/O and does not assert hardware hover
support.
