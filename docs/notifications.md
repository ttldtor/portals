# Application notifications {#notifications}

[Русский](ru/notifications.md)

Use notifications for short status messages while work continues. `ui::NotificationCenter` observes the scene-owned queue; application callbacks and expiry determine actions. Defaults and keyboard/pointer behavior are described below. See [notification options and API](../include/portals/toast.hpp).

For a loaded scene, register a code-owned native factory with its semantic schema; the resource does not supply executable callbacks. See [resource registration](../include/portals/ui_scene_resource.hpp).

![Nord: pack a task, undo it, wait for expiry, compare severity and dismiss.](images/notifications-lifecycle-dark.gif)

![Latte: the same notification lifecycle with light-theme accents.](images/notifications-lifecycle-light.gif)

## Styling reference {#notifications-styling-reference}

Notifications resolve logical `Toast` parts using the normal style. Severity classes are `.toast-info`, `.toast-success`, `.toast-warning`, `.toast-failure`; `.toast-message`, `.toast-action`, `.toast-dismiss` and `.toast-indicator` style the respective parts. Part defaults come from the resolved severity style, with indicator foreground and alert background supplied by its options before the indicator rule. These are paint subjects, not independent widgets.

Use `foreground`, `background` (`#RRGGBB`), `bold`, `italic`, and `underline` (`true` or `false`). Rules and layers follow the [style cascade](styling-guide.md); common `min-width` constraints concern widget layout rather than these paint subjects. Indicator glyph and timing are options, not PSS properties.

```pss
Toast.toast-warning { foreground: #e0b040; }
Toast.toast-action { bold: true; }
```

Use `ui::notifications(center, content)` to show short messages while the user
continues editing the content. The scene owns the queue, actions and expiry timer;
`ui::NotificationCenter` is a copyable observing handle. Clicking a notification
does not automatically move focus from an editor.

## A complete application

The [packing checklist](examples/guide_toast.cpp) changes a real in-memory
`ui::Model<bool>`. Its task row is a read-only label bound to that model. **Pack**
sets it to true; the success notification offers **Undo**, which restores false.
Expiry or dismissal removes the message while keeping the packed state. **Reset**
clears both the task and the notification queue. The application performs no file
writes or network requests.

| Command | Visible result | Lifetime |
| --- | --- | --- |
| Pack / F2 | Pack the charger; success message with Undo | 4 seconds |
| Pack again while already packed | Warning; the model remains true | 2.5 seconds |
| Reminder / F3 | Passport reminder, warning severity | 4 seconds |
| Tip / F4 | Cabin-bag advice, info severity | 4 seconds |
| Send / F5 | Explicit offline-demo failure; nothing is sent | Until dismissed or reset |
| F8 | Activate the latest eligible Undo action | While its notification exists |
| F9 | Dismiss the latest notification | Does not undo the task |
| Reset / F6 | Clear all messages and restore the pending task | Immediate |

Tab and Shift+Tab move between application controls; notifications do not take
keyboard focus. The Themes button selects Nord or Latte, and F10 quits. The GIFs
show both a successful Undo and an expired message whose task remains packed,
then all four severities and explicit dismissal. They rasterize finite native VT
output with Cascadia Code.

\include guide_toast.cpp

The complete `notificationTheme` helper adds four application severity accents
to the selected built-in palette. `Toast.toast-action` adds bold underlining to
the action; `Toast.toast-dismiss` emphasizes the close marker. These are explicit
sample styles, not additional built-in theme presets. The normal part selectors
and options are described above and below.

Build this source with the [installed-package setup](package.md), linked to
`portals::core`. The source-tree target is `portals_docs_toast`, available with
`PORTALS_BUILD_TESTS=ON`.

### Loading the body from a resource

The [resource-body example](examples/guide_toast_resource.cpp) keeps the center
and executable callbacks in C++ while loading its controls from configuration.
Build `portals_docs_toast_resource` with tests enabled. This smaller program
records a save request and offers an Undo request; it does not write a file.
F8 activates its latest action, F9 dismisses a message and F10 exits.

\include guide_toast_resource.cpp

Notifications work without a dialog host. When the application also has dialogs,
put the notification wrapper inside the host body:

```cpp
auto content =
  ui::notifications(notices, ui::column(ui::lineEdit("Draft")));
auto layout = ui::overlayHost(std::move(content),
  ui::dialog(details, "Details", ui::label("Request details")));
```

This fragment assumes a `ui::NotificationCenter notices` and a
`ui::Ref<Dialog> details`. Dialogs appear above the notification plane. The wrapper
does not add intrinsic size to its content. Removing an ordinary content child
keeps application notifications alive; removing their wrapper or closing the
scene closes the center.

## Message severity

Choose presentation directly on an owning message: `ui::toast("Saved").success()`.
The `.info()`, `.success()`, `.warning()` and `.error()` methods select the existing
INFO, SUCCESS, WARNING and FAILURE styles. The pipe forms are equivalent:
`ui::toast("Saved") | ui::success()`. The last severity modifier wins and preserves
the message's other options and actions. `.error()` requests failure presentation;
it does not report an application error or change diagnostic policy.

## Queue and expiry

| Setting | Default and meaning |
|---|---|
| `NotificationOptions::capacity` | 32 retained messages, including selected messages |
| `maxVisible` | 3 selected messages; clipping may leave fewer on screen |
| `placement`, `maximumWidth` | `BOTTOM_END`, 48 terminal cells |
| `margin`, `gap` | 1 cell each, reduced for small viewports |
| `ToastOptions::duration` | 5000 ms; `std::nullopt` keeps a message persistent |
| `dismissOnAction` | `true`: dismiss before entering the action |
| `dedupKey` | Empty disables deduplication; nonempty keys use exact case-sensitive bytes |
| `refreshDeduplicated` | `false`: retain the original payload, action, identity and deadline |
| `reducedMotion` | `false`; indicators and their alternation are separately opt-in |

Expiry starts after a completed layout first places positive clipped cells for
that particular message. This is a logical frame boundary, before terminal
submission. A queued or fully clipped message has no initial expiry deadline.
Hiding the center or blocking it with a modal dialog suspends its timer without
resetting existing absolute deadlines. Expired messages are removed when the
center becomes eligible again.

By default, overflow evicts the oldest eligible pending transient message.
Selected, persistent and running messages are protected. If no eligible victim
exists, the new request is intentionally dropped. `show(...)` discards this
policy receipt; use `post(...)` when the application needs `ToastPostStatus`, the
adopted `ToastId`, or an evicted identity. `REJECT_NEW` instead returns a typed
`NODE_LIMIT` error without changing the queue.

## Commands, ownership and errors

`show`, `dismiss`, `dismissLatest`, `activate`, `activateLatest`, `clear`,
`setVisible` and `setReducedMotion` use the existing checked short-command and
diagnostic mechanism. `snapshot()` returns an owning immutable observation with
full text, action captions, original identities and deadlines; it does not retain
callbacks or the scene. Queries do not report errors automatically.

Call center commands on the UI thread. An admitted action owns its captures and
data until it returns, including when it removes its own notification subtree.
New admission checks current identity, visibility, enabled state and modal policy.
An action can explicitly open a dialog and change focus. Action failures are
reported once and are not replayed automatically.

Pre-adoption errors preserve the old queue and timer. A successful theme or style
layer commit remains committed if later notification preparation fails; the last
notification picture is retained with a typed preparation error. Notifications
do not replace an application's error journal or install automatic error popups.

The existing diagnostic policy may stop the application after an error. Retrying
a notification command does not resume a stopped or closed host; recovery applies
while the owning services remain live.

## Styles and optional indicators

The logical `Toast` subjects expose `.toast-info`, `.toast-success`,
`.toast-warning`, `.toast-failure`, `.toast-message`, `.toast-action`,
`.toast-dismiss` and `.toast-indicator`. These are notification paint parts,
not separately focusable controls. Apply rules through the existing
[style layers](style-layers.md). Changes to their resolved paint values request
paint only when the result changes.

Messages are clipped at grapheme boundaries; snapshots retain their complete
text. The optional indicator must occupy one cell. Its background alternation
defaults to a 500 ms period when explicitly enabled. Reduced motion keeps a
static indicator. Expiry and alternation share one committed Scheduler timer;
preparation may stage one replacement. A stable center with no timed work does
not schedule animation or request recurring redraws.
