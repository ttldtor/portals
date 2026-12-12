# Observing text properties

[Русская версия](ru/text-property.md)

A [`ui::Ref<T>`](../include/portals/ui.hpp) lets you change text, register button handlers and operate editor history. Its type selects the available operations. In this example **Greet** changes the label; F10 closes the application.

Include `<portals/ui.hpp>` and attach a [`ui::Ref<T>`](glossary.md) to a
control description. The scene publishes the reference after the complete
description mounts successfully. A reference observes the widget and its scene; it
does not own either. `text()` is available for `Label`, `Button`, `CheckBox`,
public `Control` subtypes and `LineEdit`.

```cpp
#include <portals/ui.hpp>

int main() {
  using namespace portals;

  ui::Ref<Label> message;
  ui::Ref<Button> greet;

  auto scene = ui::scene(ui::vbox(
    ui::label(message, "Ready"),
    ui::button(greet, "Greet")));

  return scene
    | ui::onClick(greet,
                  [message] {
                    message.text() = "Hello!";
                  })
    | ui::onKey("F10", ui::quit)
    | ui::runApp();
}
```

## Activate a button from code

`button.onClick(callback)` registers a handler. `ui::Ref<Button>` currently has no `click()` or `activate()` method.
When integrating an existing `EventRouter &router`, invoke semantic activation on the UI thread between frames:

```cpp
auto activated = router.invoke(button.node(), {Action::ACTIVATE});

if (!activated) {
  // Report activated.error() through the application's error policy.
}
```

Here `button` is a published `ui::Ref<Button>` and the router belongs to the same tree. This uses the Enter handler path and leaves focus unchanged. Inspect a successful `DispatchResult` too: an ineligible button produces `DispatchStatus::NO_TARGET`. Success alone does not establish that a handler ran. See [`EventRouter::invoke`](../include/portals/action.hpp).
Nested `dispatch`/`invoke` inside an input or click handler returns `WOULD_BLOCK`.
For a keyboard command, sharing one callback between `ui::onClick` and `ui::onKey` is often sufficient.

## Change text

Use `message.text() = "Ready"` to replace a caption and `message.text() += "!"` to append. Both operations work on a live mounted reference on the UI thread and report failures to the scene collector.

[Build the standalone examples](examples.md).

<details>
<summary>Reference: text proxies, resources and lifetime</summary>

`=` replaces the complete caption or draft. `+=` appends to its end, irrespective
of the editor selection. `set` and `append` provide the same operations with
explicit call-site capture and chaining. Each operation returns an owning proxy
value, so a saved chain result never borrows a temporary proxy. Its `result()`
returns `expected<void, ManagedError>` for that operation; `get()` returns an
owning `expected<std::string, ManagedError>` snapshot. Snapshots survive later
widget changes and removal.

```cpp
auto changed = message.text() = text("Price: {:.2f} USD", 123.0);

if (!changed.result()) {
  // The live scene also records the original typed mutation failure.
}
```

Proxy copy/move construction copies/transfers the observation and optional
resolver. A synchronous callback may destroy the original proxy: the operation
keeps its own inputs and returns its exact result. If the original proxy survives,
it also keeps that result; completing an outer operation preserves its existing
precedence over a nested operation. Resource concatenation likewise retains its
operands through resolver callbacks. Assigning one property to another copies the source **value** into
the receiver: `message.text() = other.text()`. Self-assignment is an equal-value
no-op. No proxy assignment silently redirects a mounted reference.

Editor proxies use `LineEditOptions::programmaticChange` (RECORD by default).
`field.text(ProgrammaticChange::RESET_BASELINE)` owns an override applying to every
mutation, including append and concatenation assignment; equal RESET clears
history without another redraw or publication. See [editor history](editor-history.md)
for Undo/Redo, modes, external revisions and read-only behavior.

**Owning read-only concatenation**

```cpp
message.text() = message2.text() + message3.text();
auto saved = message2.text() + " " + text("{}", 123.0);
```

`+` reads sources into `ui::TextResult`, which owns validated `GraphemeText` or
the original typed read/resource/concatenation failure. Neither source changes,
and concatenation requests no frame. Joined bytes are resegmented across each
boundary, including combining marks and emoji ZWJ sequences. `result()` returns
an owning `expected<GraphemeText, ManagedError>` copy; this inspection can
allocate. A saved result remains usable after either source is removed.

Concatenation uses the leftmost property's width policy and **default
`TextLimits`**, rather than the source editor's draft limits. When successful
bytes are assigned/appended, the receiver validates them again under its own
width policy and limits. Different scenes on the same UI thread may therefore
measure the same result differently. No global locale or implicit cross-thread
transfer is inferred. On a failed source read, receiving assignment preserves
the source's cause and node identity; the receiving collector also records the
`text.assign.concat`/`text.append.concat` context and source acquisition origin.

**Explicit resources**

```cpp
auto localized = message.text(
  [](std::string_view key)
    -> std::expected<std::string, TextResourceError> {
    if (key == "currency") {
      return "USD";
    }

    return std::unexpected(TextResourceError::MISSING_RESOURCE);
  });
localized += i18n("currency");
auto joined = localized + " " + i18n("currency");
```

The proxy owns the adapter; explicit reference captures remain caller-owned.
It invokes the resolver synchronously only for keys, with no borrowed widget
text across user code. Resource suffixes in `+` use the leftmost proxy/result's
captured resolver. A missing adapter yields `RESOLVER_REQUIRED`; lookup and
resolver failures retain their `TextResourceError`. UTF-8/limit failures retain
the original `TextError` and byte offset. Expression validation offsets refer
to the expression; complete-candidate validation offsets refer to the joined
candidate. Valid CR/LF/U+2028/U+2029 are rejected by LineEdit as
`INVALID_ARGUMENT`, without fabricating an invalid-Unicode error.

**Drafts, failures and lifetime**

LineEdit mutations accept a local draft, move the caret/anchor to its end and
preserve its starting model revision, then apply the editor's
[confirmation mode](line-edit.md). IMMEDIATE is the
default and validates/publishes every changed candidate. ON_COMPLETION defers
publication until blur or Enter; EXPLICIT defers until Enter or programmatic
activation. All accepted changes deliver the editor's result callback.
Resolver model updates or explicit preparation do not let an older candidate
silently adopt a newer revision.

A rejected text mutation keeps the previous text, draft/selection and invalidation
state. An accepted editor candidate can subsequently fail semantic validation
or publication: it remains visible, `.result()` reports successful acceptance,
and the separate `LineEditResult` supplies VALIDATION_FAILED, CONFLICT or a
typed FAILED outcome. Earlier successful operations in a chain remain successful. Equal-value
replacement and empty append do not request redraw. Application effects made
explicitly inside resolvers or observers are not rolled back.

Construct references on the receiving UI thread. Publication occurs only after
the complete mount succeeds; failed mount leaves them empty. Copies and
destruction may move across threads after synchronized publication, but widget
operations remain UI-affine. `node()` retains the existing UI-only low-level
contract. Mutation is rejected during a frame, managed preparation/reporting,
or a nested fluent text operation, including through a second reference slot.
The caller must keep the invoking proxy alive until its call returns.

Retired nodes produce `STALE_NODE`; closed/destroyed or unbound observations
produce `CLOSED`. Operations check the immutable thread identity before mutable
scene state and return `WRONG_THREAD` on another thread. A foreign thread, an
unbound reference or a destroyed/closed scene cannot safely record into the
scene collector; the returned proxy still exposes the typed local failure.
The resolver may remove its target, close or destroy the scene; mutation
rechecks liveness afterward and guard cleanup owns only its UI-affine busy
flag. The reference does not keep the scene alive.

Expression formatting, reference construction, resolver capture and copying
owning results may allocate before a receiving operation begins. Inside the
mutation/concatenation boundary, allocation failure is typed `NO_MEMORY`, and
capacity failure is `NODE_LIMIT`. Diagnostics retain the original cause when
breadcrumb allocation fails. Checked `get()` does not report failures; fluent
mutations report to the existing bounded collector without changing runtime
stop policy. For Ref-first factories, callback shorthand and lazy scene pipelines, see
[declarative composition](declarative-ui.md).

</details>


## Read caption, draft and committed text

Use read-only sources when code needs to distinguish an editor draft from its
model value. Ordinary text changes still use `field.text() = ...` and `+=`.
These fragments assume successfully mounted references:

```cpp
auto caption = label.captionText().snapshot();
auto draft = field.draftText().snapshot();
auto committed = field.committedText().snapshot();
```

Each result is `std::expected<GraphemeText, ManagedError>`; check it before
accessing the text. A successful snapshot owns its storage and remains usable
after the control or scene is destroyed. Copying a `TextSource` neither reads
text nor creates a subscription. A source retains an observation of the original
control identity and does not look up a replacement after removal or slot reuse.

| Source | Observed value |
|---|---|
| `captionText()` on a `Control` reference | Current caption, excluding button decorations |
| `draftText()` on a `LineEdit` reference | Visible editable text, including intermediate or invalid input |
| `committedText()` on a `LineEdit` reference | Latest bound model value, including an external update not yet adopted by the draft |

Read sources on their owning UI thread between frames. Reading before mount or
after scene closure returns `CLOSED`; foreign-thread and stale-node failures
retain their typed cause. A retained successful snapshot has no live UI access.
`committedText()` validates external model bytes under the editor's text limits
and width policy. Malformed UTF-8 or an excessive value returns the original
text error; a valid line separator returns `TreeError::INVALID_ARGUMENT` without
a `TextError`. Neither failure returns the previous value or draft. Reading does not call the
application validator, change history, publish a value or report an error
automatically. For scene-owned live capture and text-to-list transforms, see
[the bindings guide](bindings-guide.md#live-text-transforms).

## Construct a caption from text or a resource

Labels and buttons accept owning `TextValue` expressions as well as ordinary
strings:

```cpp
auto count = ui::label(text("Count: {}", 42));
auto close = ui::button(text("Close"), [] { ui::quit(); });
```

An `i18n(key)` expression needs an explicit `TextResolver`; pass it as the final
argument after style and size policy, for example
`ui::label(i18n("title"), {}, {}, resolver)`. The recipe owns the expression and
resolver. It resolves once at mount; resource failures preserve their typed
cause. It does not subscribe to locale changes or load a localization bundle
implicitly. [Text values](compact-examples.md) explain formatting and resource
resolution.
