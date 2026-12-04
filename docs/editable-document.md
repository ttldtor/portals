# Edit a windowed document {#editable-document}

[Русская версия](ru/editable-document.md) · [Guides](guides.md) · [DocumentView](document-view.md)

Use `EditableDocument` when an application must replace selected text, keep Undo/Redo
independently of its views, and read bounded windows without copying the complete
backing document. Two `DocumentView` controls can read the same current model while
keeping separate reading places. A `LineEdit` is useful for the finite replacement
draft; it does not become storage for the document.

The model is a local overlay over an existing read-only `ByteDocumentProvider`.
It does not write the backing file. An accepted edit remains accepted if the UI
closes before its asynchronous completion is delivered.

## Start with the small model consumer

The complete [installed-package consumer](../tests/package_consumer/editable_document.cpp)
creates an owning memory provider and shared `SourceBudget`, reads a window,
prepares and commits a replacement, then prepares and commits Undo. It handles
construction, source and edit failures and joins its finite worker. It needs only
public installed headers; [this translation unit](../tests/package_consumer/editable_document_header.cpp)
also includes `editable_document.hpp` on its own.

Build it against an installed SDK:

```cmake
cmake_minimum_required(VERSION 3.24)
project(EditableExample LANGUAGES CXX)
find_package(Portals CONFIG REQUIRED)
add_executable(editable-example editable_document.cpp)
target_link_libraries(editable-example PRIVATE portals::core)
```

```powershell
cmake -S . -B build -DPortals_DIR=C:/path/to/sdk/lib/cmake/Portals
cmake --build build --config Release
```

The consumer returns `0` after a successful read/edit/Undo cycle and `1` with a
failure on stderr. Its memory baseline needs no input files and performs no
physical writes. The core target supplies its supported language requirements.

## Run the two-view workbench

The complete [workbench](examples/guide_editable_document.cpp) uses ordinary
`ui.hpp`, `ui::scene` and `ui::runApp`. Its application-local
[session](examples/editable_document/session.cpp),
[owning state](examples/editable_document/workbench.hpp) and
[custom baseline](examples/editable_document/baseline.hpp) are part of the full
example. Compile the two `.cpp` files and link `portals::core`.

The CMake targets stage `docs/examples/editable_document/fixture.txt` as
`editable-baseline.txt` next to the executable. For a manual build, copy that
fixture under the same name. It contains the fixed demonstration text declared by `FIXTURE_TEXT` in `baseline.hpp` and
starts with `Replace this text.`. The example opens this fixture read-only and
never creates or overwrites it. Invoke the staged executable using its absolute path from any working
directory; it finds the fixture next to its executable path. Keep application
files elsewhere: **Recover baseline** discards the demo model's local overlay
and history, but does not modify any file.

![Nord workbench](images/editable-document-dark.gif)

![Latte workbench](images/editable-document-light.gif)

The top row keeps Nord and Latte controls in the same position. Both framed
readers are current views, labeled **View A** and **View B**. The status shows
the source, local version, dirty state, current byte selection, prepared state,
busy state and any need to reconcile. The separate failure line retains the
operation's diagnostic.

| Action | Result |
|---|---|
| F2 — Prepare | Copy the finite replacement draft and prove an exact edit of the current model selection on a worker. No bytes are published. |
| F3 — Commit | Publish the READY preparation as one local transition and refresh both readers through checked APIs. |
| Ctrl+Z / Ctrl+Y | Prepare and commit real Undo/Redo in the same model history. |
| F4 — Cancel | Request cooperative cancellation of running work, or abandon retained preparation when idle. |
| F5 — Reconcile | Observe the authoritative session on a worker, then refresh both readers and status. |
| F6 — File / Custom | Switch between the two demonstration sources, retiring preparation and preserving each model's history. |
| F7 — Conflict custom | Replace the custom provider's immutable payload with a new revision. The old model reports the conflict. |
| F8 — Recover baseline | Explicitly accept a newly created cold model for the selected source; retire its old local overlay/history and reading marks. |
| F10 / Ctrl+C | Close the scene and join the existing application's owned workers. |

Startup selects the known fixture word `Replace` through an empty-replacement,
selection-only transaction after reading its actual prefix on a worker. The demo
word is selected only before ASCII whitespace or definitive EOF. Unrecognized,
incomplete or combining continuations use the neutral entry selection;
initialization never inserts a fixture literal into source bytes. After a successful replacement the model selection
covers the inserted text. Every later Prepare reads that current selection and
its exact version; replacing a longer or shorter draft never reuses the initial
seven-byte range. Prepare captures both selection and version; a selection-only
change with the same byte revision is refused instead of changing the write target.
The replacement input accepts at most 256 UTF-8 bytes under
its explicit `TextLimits`; the windowed document has no corresponding size cap.

The source adapter is the existing `FileDocumentProvider`; the custom provider
publishes immutable payloads behind its own mutex. It releases that mutex before
calling the model. Separate file adapters use their own cold instances. No UI
callback calls `metadata`, `read`, proof or transaction methods.

## Understand preparation and publication

Create a cold `EditableDocument` with the baseline and one shared `SourceBudget`.
Cold construction does not open or read a file. `observe`, `metadata`, `read`,
`beginEdit`, `advanceEdit`, history operations and commit run on a worker.

1. Capture `EditableDocumentObservation.version` and its byte selection.
2. Call `beginEdit` with disjoint `EditableTextReplacement` ranges in that base
   revision, and the intended selection in the final text. Admission copies
   borrowed replacement strings before returning.
3. Repeatedly call `advanceEdit` while its state is PENDING. Each step separately
   bounds source bytes read and bytes processed through `EditableTextProofOptions`.
   A terminal proof error leaves the owner in FAILED; discard it before preparing
   another operation. Cancellation returned before advancing leaves PENDING work
   resumable with a fresh stop token.
4. Commit only READY staging with `commitEdit`. Publication requalifies the
   exact model/version, history generation and source token. All replacements
   publish together, or none do.

For a view with its own cursor and selection, use `beginEditWithSelection` with
both the exact selection before the edit and the desired selection afterward.
The model proves the supplied original selection against the captured base and
stores it in the same staged history entry. Undo restores that view's pre-edit
position, even if another view last published a different model selection.
Preparing this operation does not publish an intermediate selection change.
The original `beginEdit` continues to capture the model's selection.

Selection proofs certify each endpoint independently on the same captured root.
They do not certify every byte between the endpoints. Malformed text in an
unexamined interior can therefore remain undiagnosed; earlier releases could
report it incidentally while scanning the entire selection. A malformed or
non-boundary endpoint still refuses the operation. Replacement-range validation
is unchanged: deleting a large selected range can require linear, cancellable
proof work, while retaining only bounded windows.

READY staging owns its roots, copied text, proof and reserved history/map storage.
Destroying it abandons that preparation. The workbench retires its previous
staging when a new Prepare, Undo or Redo intent arrives, before worker-side
observation or admission. A failed new draft therefore cannot leave an older
workbench Commit pending. Direct model clients choose their own ownership policy
and may retain independent preparations; a rejected `beginEdit` does not itself
retire another READY preparation. Retiring staging leaves accepted bytes and
history unchanged. Cancellation before acceptance does not
publish bytes. Cancellation after acceptance does not roll back the receipt.
Keep the scalar `EditableDocumentReceipt` in authoritative session state **before**
allocating a reply or attempting asynchronous delivery.

The workbench uses the existing `ui::async` and `AsyncContext::background` path.
One shared busy guard covers every mutator. The worker callable captures the
serialized mutable session; immutable commands and replies own only text and
scalar values, without UI handles or model pointers. A new cold model travels
only in the worker callable's owning capture. The UI catalog keeps its matching
cold reader descriptor, keyed by generation. Cold setup explicitly admits
`ByteDocumentSource` and its descriptor before dispatch; the candidate is observed
and initialized before replacing the old session model. Admission or initialization
failure preserves the old model/history. Both checked view bindings remain
independently fallible after acceptance and reconcile from the accepted session.
A matching refused recovery keeps its diagnostic through reconciliation; a late
foreign reply cannot bind another generation.

`configure` precedes creation of the automatic application pool. Startup first
awaits `AsyncContext::after(0ms)`, then submits background work through ordinary
run dispatch. No borrowed executor or second runtime is needed. On an async
failure or a new mount, the same action path reconciles authoritative worker
state before changing status or refreshing readers. Retired controls receive no
updates. The catalog outlives a retired scene so a later mount can find an
accepted cold generation whose first completion was discarded.

## Bounds, text and reading positions

An unknown `byteExtent` remains unknown. A short non-final read is not EOF;
finite edits need no total length. Shared `SourceBudget` credit bounds owned
implementation storage, retained roots/history, source pages and view work.
Credit is distinct from process RSS and from the size or storage of the external
provider. Retained old windows and cancelled work stay charged until their owners
release them. Budget refusal is backpressure, not evidence that the whole
document is too large.

UTF-8 offsets are not automatically grapheme boundaries. Exact Unicode proof can
require a long replay in bounded steps when the provider supplies no trusted
nearby reset context. The API does not promise whole-file validation, fixed
latency, or a size-independent number of source reads. A configured cluster
admission limit may refuse one large cluster; it is not a logical-line limit.

Writes retain their exact original target. A stale write never follows a
reading-position snap. Reading marks may resolve to an exact or nearby surviving
boundary through `PositionResolver`. The workbench captures View A and View B
independently, qualifies each mark by resource, lineage and revision, maps it on
a worker, and applies only a proven result. If temporary capacity pressure
prevents mapping a retained mark after an accepted edit, the workbench keeps the
previous view requests and asks for F5 reconciliation. Retrying after capacity
returns restores both places without discarding the accepted edit. Recovery creates a new logical
identity and resets old reading marks rather than interpreting their offsets in
the new document.

## History, conflicts and saving

One multi-range batch is one history transition. Aggregate equal-byte edits can
change selection without changing publication revision/content state or losing
Redo. Changed edits branch history normally; `stopGrouping` retires older staging
without changing bytes. History and mapping retention are finite configured
capacities, shared with the accounting root, independently of total document size.

A detected baseline revision mismatch remains a conflict. Observation does not
silently rebase or reset local history. The stock file adapter's observed
identity, extent and timestamps are metadata tokens, not an operating-system
snapshot; an overwrite preserving those tokens may affect unread bytes. Use a
provider with stronger guarantees if the application requires them.

`beginSave` returns a content-qualified ticket; it performs no physical write.
Export the captured content through your application's writer, then call
`acknowledgeSave` only after that write succeeds. Dirty compares logical content
state with the acknowledged savepoint, independently of publication order.
SaveAs does not require replacing the logical model or discarding history. A save
ticket alone does not pin unread bytes of a weak mutable backing source.

## Measured bounded-window workload

A Windows x64, MSVC 19.51 Release qualification used generated read-only ASCII
files with 64-byte rows and 32 local replacements near the start. Three independent
processes per case constructed one or two visible `DocumentView` controls and
one edit button using the ordinary application and automatic workers. The viewport was 100 × 24 cells;
the reader region was 12 rows, full width for one view or split between two.
The views refreshed after the edit batch and accepted its final revision.

| Baseline size | Ready application RSS, one view | Ready application RSS, two views |
|---|---:|---:|
| 1 MiB | 9.63–10.20 MiB | 9.69–9.73 MiB |
| 16 MiB | 9.62–9.66 MiB | 9.72–9.73 MiB |
| 256 MiB | 9.62–9.64 MiB | 9.69–9.73 MiB |

These are live-process samples before closing the views. The lifetime process
peak was 11.29–11.89 MiB. Both include the application, workers and qualification
helper, with a discard-output terminal; they exclude a native terminal host.
The shared root limit was 8 MiB. Ready-state retained credit was about 1.77 MiB
for one view and 2.44 MiB for two. These credit snapshots are not exact transient
high-water measurements or whole-process memory limits.

A separate public-model workload retained old byte pages while editing and checked
one Undo, with zero source I/O during cold construction. It also read a generated
unknown-length source starting at offset 4 GiB without allocating that prefix. Provider bytes
read are cumulative work, not simultaneously retained memory. All measured
owners released their credits back to the original empty root.

The API is bounded per advancement, not constant-time for every edit. In the
separate file workload, preparation had approximately 30 ms median and 58 ms p95;
commit p95 was below 0.15 ms. A generated-source workload with 128 sequential
accepted edits reached approximately 298 ms preparation p95, illustrating preparation cost at
that edit count. Timing values are medians of the three per-process statistics;
they are not interactive latency guarantees. OS caches were not evicted. No
historical equivalent baseline, physical presentation or per-edit view-frame
rate was measured.

See the [public API](../include/portals/editable_document.hpp),
[read-only document guide](document-view.md), [text anchors](text-anchors.md) and
[UI coroutine guide](ui-coroutines.md) for the corresponding contracts.
