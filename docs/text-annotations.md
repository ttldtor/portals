# Text annotations and presentation

**Status: design contract.** This page defines the common boundary for text annotations in editable and read-only consumers. It does not introduce a new public C++ interface, stabilize an ABI, or add a language-engine dependency. Existing APIs remain the implemented entry points.

## Source and result ownership

A provider reads an immutable owning UTF-8 snapshot. Its semantic snapshot key includes logical resource identity, session or compatible-history lineage, the exact content revision, decoding policy, language profile/options and backend identity/version. Per-view lifetime and request generation qualify delivery separately: two live views may reuse the same immutable semantic result while having different delivery guards. Restoring older bytes through Undo does not restore an older revision, and changing a theme does not change content revision.

Requests and results own all source, range, role and option data they need. No deferred operation retains a `string_view` into a live mutable editor, a widget reference, a borrowed Reader paragraph, or a callback-owned temporary. A result may outlive its requesting view. Releasing it performs no UI callbacks.

Annotation offsets are half-open UTF-8 **source-byte** intervals, before tab expansion, wrapping, clipping or decoration. The source adapter identifies its representation. Reader's logical UTF-8 after format extraction differs from raw HTML/EPUB bytes. Region-to-document mappings validate paragraph/span boundaries; synthetic separators and lexer-only EOF suffixes are never claimed as original source ranges. Raw UTF-8 and canonical-LF snapshots also cannot share offsets without an explicit checked map. Intervals must be nonempty, in bounds and aligned to declared scalar boundaries. Editing still requires extended-grapheme boundaries. Projection uses **CLUSTER_FIRST**: the role at the first source scalar determines the whole grapheme's syntax style. It does not split a grapheme or CRLF, and does not authorize an edit at a scalar-only boundary.

An immutable result is validated before publication. Within each resolved annotation layer, intervals are sorted and nonoverlapping. An adapter that combines authored and lexical information resolves their semantic precedence before returning that layer; it must not discard the original authored information merely to fit a smaller vocabulary. Different layers may overlap only under an explicit compositor policy.

## Semantic roles and adapters

Roles describe meaning, not foreground/background colors or terminal escape sequences. A role needs a stable namespaced semantic key and a declared deterministic fallback directly to a known role or plain body text. Unknown or cyclic fallback chains are rejected before publication. Keys are owning values or belong to an immutable intern table pinned by the result. Consumers preserve unknown keys through adaptation when they retain results; an unsupported key renders with its fallback. Examples use `syntax.keyword`, `syntax.type`, `syntax.function`, `syntax.attribute` and `reader.prompt`, `reader.output`, `reader.diff-added`; these are reserved namespace examples, not a frozen exhaustive catalogue. This extensibility is a contract requirement for a future common result API, not a change to the current `SemanticRole` enumeration.

The existing Portals `DocumentHighlighter` is one bounded scanner adapter. Its `TokenRun` carries source-byte offsets and the current `SemanticRole` vocabulary. It supports plain text, lexical PostgreSQL/MySQL and Markdown source. Its scanner checkpoint owns fixed state but does **not** prove source identity, revision, decoding policy or language options. Its next-byte position is the scalar admission frontier, not a guarantee that every earlier token has been emitted.

Reader currently has richer roles and authored-book policies, including code-region language hints and transcript formatting. These remain Reader adapter concerns. Its current full-region Lexilla bridge does not become an incremental, cancellable shared editor backend by satisfying this semantic boundary. Lexilla and other engines remain optional future adapters with their own licensing and qualification; this contract adds no mandatory dependency.

## Work, cancellation and invalidation

Each adapter declares separate bounds for source admission and pinned snapshots, copied/interned keys, run count and bytes, working/staging storage, published results and caches, checkpoints, and work per turn. Source-budget admission capacity and retained storage are separate bounds; neither is process RSS. Finite resident snapshots do not imply support for editing an arbitrarily large file.

Cancellation is checked between bounded work quanta. There is at most one active request and one replaceable newest request per consumer/capability. An uncooperative engine requires a separately qualified containment strategy; marking a request cancelled does not stop its CPU use or release memory still owned by that engine.

An edit invalidates every annotation whose lexical context depends on the changed range. Reusing an unchanged prefix requires proof; resuming from the visible row or an arbitrary byte offset is not such proof. Reusing a checkpoint or converged suffix requires the adapter to prove the source/version/options relation and lexical state. A cold scan from a proven initial context is a valid fallback; incremental convergence is not implied by the common contract.

Invalidation, edits, view retirement and final result qualification/publication are serialized on the mutation owner/executor, or by a demonstrated equivalent atomic transaction. A valid lifetime/publication guard covers the entire check-and-commit interval; no UI borrow precedes that guard. No user callback or suspension occurs between checking the live source/delivery keys and installing the result. Notifications follow accepted state. This requires neither a new scheduler nor a thread-safe mutable document API.

Publication rechecks the live resource, lineage, content revision, representation, backend, language/options and request generation at that same admission point. A stale completion is discarded even when the requesting view did not perform the edit itself. Navigation-only generation or caret checks are required for caret-dependent services, not invented as a content revision for ordinary syntax. Publication of roles never edits source or history.

The scanner statuses for input exhaustion, output capacity, work exhaustion and completed EOF remain distinct. EOF may require additional output-drain calls. Results carry explicit covered source intervals and accuracy. Only a fully qualified completed result can claim exact coverage. Exact means proven source context and complete declared coverage within the chosen lexical profile; it does not claim AST semantic validity or confidence in language autodetection. Preview results declare their unproven lexical context and coverage; pending, preview, exact, unsupported, cancelled and resource-limited states must not be conflated. When no current usable annotation exists, plain text remains available. Old-revision color is never applied to changed source. Annotation failure preserves an already accepted edit or Undo; it never partially commits the live model.

## One layout and paint path

Text layout remains the single owner of grapheme, tab, line-break, wrapping and clipping geometry. The annotation adapter projects source intervals onto that geometry; it does not create one widget per token or another terminal-output owner. Paint consumes immutable prepared text and annotations and does not run a lexer.

Themes map semantic roles to styles independently of annotation production. A theme or palette change reprojects style without rerunning the lexer or editing source. Reader's mixed-presentation revision is separate from semantic content revision. Authored-role precedence is resolved before style mapping; authored attributes, links and row backgrounds remain available, and a lexical style changes only its declared attributes. Presentation order is structural/base style, resolved syntax, decorations/search, selection, then caret. Gaps in syntax coverage mean no override. A consumer with a different compositor policy declares that policy explicitly.

Clipboard extraction uses source ranges and source bytes, without syntax colors, line numbers or viewport clipping. A receiving editor computes its own annotations. Formatted clipboard formats require a separate explicit capability.

## Qualification responsibilities

Portals owns this common boundary and its scanner adapter. Reader owns its source/role adapter, corpus policy and consumer tests; TextArea owns editable revision invalidation, selection/caret composition and view lifetime. Neither consumer can declare the other's physical rendering or timing verified from a shared unit test.

Required adapter checks include invalid/out-of-range/overlapping spans, split Unicode boundaries, delayed EOF output, result/work limits, cancellation, stale completion after another view edits, theme changes without lexical work, and plain fallback. Incremental adapters additionally compare against a fresh exact scan on edits before, within and after multiline lexical constructs. Measurements identify actual source, revision, engine/options, build and workload; an engine-free or hidden probe is not a physical-terminal frame-rate measurement.
