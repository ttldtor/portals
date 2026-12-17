# Source-qualified text annotations {#text-annotations-guide}

[Русская версия](ru/text-annotations-guide.md) · [Guides](guides.md) · [Design contract](text-annotations.md)

Use `TextAnnotationSnapshot` to own finite UTF-8 input and `TextAnnotations` to
retain semantic roles for exactly that input. `TextAnnotationScan` adapts the
existing plain, PostgreSQL, MySQL and Markdown-source lexical profiles. Another
backend can produce the same validated result with `TextAnnotationBuilder`.
Language detection, AST analysis and incremental convergence are separate
capabilities.

## A complete finite scan

The following program scans a fixed SQL string and publishes its completed
result. It opens no terminal window and writes no files. Exit zero means the
qualified result was installed; exit one reports a setup, admission, scan or
publication failure. All owners release through RAII.

\include guide_text_annotations.cpp

Build the `portals_docs_text_annotations` target with examples or tests enabled,
or compile this file as an [installed-package consumer](package.md) linked to
`portals::core`. The program runs the finite worker payload directly because it
has no UI. An application calls that payload from its existing
`BackgroundJob::run`, then delivers the owning completion through its scheduler.
`BackgroundJob::publish` runs on a worker and cannot commit UI state itself.

## Source identity and storage

The semantic key contains the logical resource, session, exact content revision,
representation, decoding policy, explicit language/options, backend/version,
region identity and source extent. Two code blocks in the same book need
different region qualifiers. Undo that restores identical bytes still advances
the content revision. Region-local run offsets are UTF-8 byte offsets before
layout; `sourceOffset` describes the region's origin in the declared source.

`Snapshot::create` copies and validates scalar UTF-8 without changing CRLF or
building a grapheme index. `key()` and `text()` are borrowed from the pinned
snapshot. The PMR strings in a snapshot's key belong to its fixed arena. Retain
the snapshot when retaining those references. An ordinary caller key owns its
strings through the caller's allocator.

`TextAnnotationLimits` separates snapshot bytes, key bytes, role count/key bytes,
run count, result/staging capacity and scan workspace. The builder reserves
bounded role/run capacity; `storageBytes` reports its required arena envelope.
`SourceBudget` charges capacity before allocation and releases credit after the
last snapshot/result owner. These charges are not process RSS. `WOULD_BLOCK`
leaves current plain text available; `PAGE_TOO_LARGE` requires a smaller request
or a deliberately larger limit.

Role keys such as `syntax.type` and `reader.prompt` remain intact even when the
consumer only supports their direct `SemanticRole` fallback. An empty fallback
means no style override. Fallback chains are not part of this API. The builder
rejects malformed keys, conflicting definitions, invalid role indices, overlaps,
out-of-bounds intervals and split scalar boundaries before returning a result.

## Work and publication

`qualify(key, options)` records the actual scanner configuration. `create` checks
that qualification instead of trusting a language label. The built-in adapter
accepts `raw-utf8` and `canonical-lf`; the latter rejects CR. A UTF-8 BOM stays in
the snapshot and coverage, with no lexical role assigned to its bytes.

Call `advance` between cancellation checks until `DONE`. `NEED_INPUT`,
`OUTPUT_FULL` and `WORK_LIMIT` describe different progress boundaries; confirmed
EOF can require further drain calls. `result()` returns `WOULD_BLOCK` until all
output is finalized. A failed or cancelled scan exposes no partial exact result.
EXACT describes complete declared coverage in the selected lexical profile.

`TextAnnotationSlot` runs on its creating mutation-owner thread. On an edit,
invalidate intent before fallible snapshot preparation. `request` replaces the
single pending intent and removes an incompatible current result. `takePending`
returns `WOULD_BLOCK` while the previous `TextAnnotationWork` lease remains live.
Retain that lease through actual execution, including a cancelled backend still
running; copying a delivery ticket or retaining a result does not retain activity.
If executor submission fails, retain the work for retry or release it and request
the current snapshot again. The slot does not submit, retry or schedule work.

On completion, obtain the outer view/model lifetime guard before borrowing live
state. On that same mutation owner, compute a fresh live key and call `publish`
without a callback or suspension between qualification and commit. Notify only
after accepted state. Wrong-thread, retired, superseded or incompatible delivery
is rejected. A reusable result never retains its requesting view.

During frame preparation, call `current(freshLiveKey)` and pin matching immutable
text and annotations together. Paint consumes that prepared frame; it neither
reads the mutable model nor runs a lexer. Project scalar intervals through the
existing layout with CLUSTER_FIRST, retaining base/authored attributes and the
syntax → decoration/search → selection → caret precedence. Theme changes map
roles to styles without reclassification. Clipboard extraction uses source bytes.

## Backend boundaries

The common layer adds no scheduler, renderer or mandatory language engine.
Reader supplies book extraction, authored precedence, language hints and checked
region mapping. It delegates supported lexical work to Portals' shared code-syntax
backend and can build annotation transcripts through `TextAnnotationBuilder`.
That integration has its own work bounds and cancellation points; it is separate
from the resumable finite scanner shown above. Editable TextArea integration owns
model invalidation and prepared-frame geometry. Neither adapter is implied by merely
constructing a slot or an immutable result.
