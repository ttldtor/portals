# Edit the current record {#record-edit}

[Русская версия](ru/record-edit.md) · [Shared navigation](model-navigation.md) · [Model switching](view-models.md)

Use an edit session when a list selects a record and a form edits its fields.
The session owns the draft and its editing history independently of the temporary
controls. Returning to a record restores its draft; changing the current row does
not redirect an edit that started on the previously displayed record.

Include `<portals/ui_model_edit.hpp>` for this optional API. For a declaration
containing multiple typed fields, use [current-record forms](model-forms.md).

Use session and field operations on the UI thread, including retained-draft
inspection and receipt application. Background work receives owning request
values; deliver its receipt through the existing UI delivery path before calling
`applyReply()`. Shared ownership does not make the mutable session thread-safe.

## A city directory

Choose a city, change its name or country, and choose Save. In this example the
session uses `EXPLICIT`: moving to another city keeps the first city's draft.
Return to it to continue editing. Cancel restores the current record's accepted
value. Use Up/Down while the list has focus, and Tab to move between the list,
fields and buttons. F2 saves, F3 cancels, and F10 or Ctrl+C exits.

![Edit a city, navigate away and restore its draft](images/record-edit.gif)

[Complete source](examples/guide_record_edit.cpp):

\include docs/examples/guide_record_edit.cpp

## When values reach the model

The session reuses the ordinary editor's modes and validation:

| Mode | Publication and navigation |
|---|---|
| `IMMEDIATE` | Valid input reaches the model during editing. Invalid intermediate text remains a draft of its original record. |
| `ON_COMPLETION` | Completion attempts to publish. A user transition is rejected while validation, conflict or pending completion prevents leaving the existing target. |
| `EXPLICIT` | Navigation retains drafts by record. Commit applies the current edit; cancel discards its draft in favor of the current accepted value. |

A forced deletion cannot be vetoed. An uncommitted draft remains associated with
the missing target for explicit inspection or recovery; a nearby surviving record
is a reading destination, never a replacement write target. Closing the source
prevents further writes. Closing the edit owner does not promise automatic
persistence: longer storage requires an explicit application-owned export or owner.

Undo and Redo belong to the original record and field. They are not commit/cancel,
and an external change cannot be overwritten by applying the old history silently.
Retention is bounded. Admission failure keeps the previous draft and current
position rather than evicting dirty input to make room.

`EditOptions` defaults to 128 retained field targets and a 4 MiB logical owning-
payload budget. It accounts for retained values and text/history capacities;
allocator bookkeeping, temporary preparation and memory owned by callers or
backends are outside that budget. It is not a process RSS limit. Ordinary editor
text limits also continue to apply.

## Fields and source guarantees

`field(&City::name)` is a process-local selector. An explicit key such as
`field("city.name", &City::name)` gives an adapter an owning schema identity.
A member pointer is not a portable field identifier.

A write is qualified by the resource and lineage, bound model incarnation
(`sourceSession`), edit-request namespace (`session`), exact record, field,
expected version and request sequence. The model incarnation is an SDK identity,
not the remote server's generation. Conditional endpoints check the
precondition together with applying the write. An update to another record need
not conflict; record-level versioning may conservatively conflict on another
field of the same record. Direct model writes are external changes to an active draft.

Request admission and backend acceptance are different outcomes. A pending reply
does not clear newer dirty input. Late replies remain attached to their original
target and cannot overwrite a newer accepted result. The session reports each
field separately through `lastResult()`. A successful checked `commit()` means
the command was admitted; inspect the per-field receipts to distinguish pending
work from acceptance. `commit()` and `cancel()` return the existing
`EditorCommandResult`, also used by editor Undo/Redo. Return it directly from a
managed handler; use `.result()` when explicit checked error handling is needed. Separate field submissions are not one atomic transaction.

In a bound text field, Escape cancels that field. The example's Cancel button
and F3 cancel the current record's fields. If a refreshed accepted value exceeds
the retention budget, cancellation reports a recoverable limit and preserves
the existing draft.

Cancel removes the local draft; it does not withdraw or undo a write already
admitted by a backend. That request remains pending, and new input for the same
field waits for its receipt. Discarding a live in-flight target returns a checked
`WOULD_BLOCK`; after source closure its orphan can be inspected and discarded.

An asynchronous adapter must also check its own backend incarnation together
with applying the write. Ignoring an old UI receipt cannot repair a stale write
that a backend has already applied.

Read-only sources keep navigation and readable fields. Having no current record
does not make scene construction fail. External adapters use bounded field-value
access and the existing worker/delivery path, without loading the full model or
performing blocking I/O in an input handler. Large text and custom widget mapping
have their own capabilities; an ordinary field binding does not imply a full
in-memory copy is suitable for every source.

For a retained text editor, `field.draftText(originalTarget)` copies its exact
owning bytes without parsing or source I/O. This permits explicit recovery of a
malformed typed draft after its record was removed. It returns `nullopt` for a
target without text state and preserves checked affinity/liveness errors.

For text-document selection, bookmarks and savepoints, see [text anchors](text-anchors.md).

## A form over keys of unknown extent

The keyed workspace edits one exact record without a list or a row count. The two
in-memory sources, Atlas and Boreal, compute their initial scalar values from a
stable key. Reads do not populate a cache. Only published field overrides occupy
the backend's sparse store. Apply publishes to the running source; exiting loses
these in-memory changes.

[Complete application](examples/guide_large_model_field.cpp) and
[complete provider and workbench declarations](examples/large_model_field/workbench.hpp)
include the conditional adapter, source identities, validation and error paths.
Build the `portals_docs_large_model_field` target; run `large-model-field` (or
`large-model-field.exe` on Windows). It takes no command-line options. F10 or
Ctrl+C exits normally; startup or runtime failure returns a nonzero exit code.

![Keyed form in Nord: distant record, draft restoration and conflict](images/large-model-field-dark.gif)

![The same keyed form in Catppuccin Latte](images/large-model-field-light.gif)

| Action | Key |
|---|---|
| Apply / cancel current drafts | F2 / F3 |
| Change the current name externally | F4 |
| Select Atlas / Boreal | F5 / F6 |
| Select entry / nearby / distant key | F7 / F8 / F12 |
| Switch dark / light theme | F9 |
| Move focus / select editor text | Tab / Ctrl+A |
| Quit | F10 or Ctrl+C |

Edit the distant key, select Boreal, then return to Atlas. The same mounted
`formField` controls restore Atlas's distant key and its draft. Each source button
passes an entry bookmark: `REMEMBER` uses that fallback only on the first visit,
then restores its checkpoint, including an intentionally empty current. Selecting
the already active source preserves its position. `RESET` instead uses the supplied
position. The caption reads the accepted `navigation.current()` channel, so a
refused source transition cannot display the destination prematurely.

The application uses `ui::navigation<Record>(resource, sourceSession, initial)`,
`ui::edit` and explicit `edit.field("name", &Record::name, endpoint)` bindings.
The distant action calls the existing managed `setCurrent()` with a qualified
bookmark. There is no client-maintained visited flag, current-key mirror or draft
history. Source incarnations remain stable across switches; reopening a source
would require a fresh incarnation and independent backend-generation checks.

To see a conflict, edit Name, press F4, then F2. The external source value remains
accepted and the local candidate remains visible. F3 discards the candidate and
reloads the source value. Empty or oversized candidates remain visible with
validation feedback. The result label reports each actual field receipt; command
admission alone never means publication, and separate field writes are not atomic.
The adapter checks the resource, full row identity, schema field, source
incarnation and expected field version together with publication. Requests also
carry the SDK's edit-session namespace and positive sequence.

The example's `Limits` defaults allow 96 UTF-8 bytes per accepted field and 128
published field overrides across both sources. These are sample backend limits,
configurable when constructing `Workbench`; `fieldBytes` must be at least 32 to
hold every generated default and `overrides` must be positive. Exhaustion rejects
the new publication without eviction. Reading or jumping to a distant key does
not consume override slots. The SDK's independent default retention limits remain
128 field targets and 4 MiB of logical owning payload; ordinary editor text/history
limits also apply. None of these limits describes process RSS or the logical
population. Editing individual enormous strings with a caret window is separate
from this scalar form.
