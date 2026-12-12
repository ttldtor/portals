# Masked input {#masked-input}

[Русская версия](ru/masked-input.md) · [LineEdit](line-edit.md) · [Form fields](form-fields.md)

`ui::maskedInput(ref, "AA-9999")` helps enter a fixed required shape. Type or
paste `AB1234` and the editor inserts the separator, producing `AB-1234`.
Incomplete or wrong input remains visible and undoable. Only a complete matching
candidate can reach the committed string source.

## Complete applications

\include guide_masked_input.cpp

Build this minimal program with target `portals_docs_masked_input`. The
[shipment form](../examples/masked_input/main.cpp), target
`portals_masked_input_example`, adds shared state, a read-only committed copy,
completion mode, field validation and ordinary buttons. The Themes button or
Ctrl+K, Ctrl+T switches between Nord and Latte without replacing the input models. Enable
`PORTALS_BUILD_EXAMPLES` for that target. Both applications finish with
`ui::runApp()` for terminal restoration and scene cleanup.

![Masked input in the Nord theme](images/masked-input-dark.gif)

![Masked input in the Latte theme](images/masked-input-light.gif)

Illustrative rasterizations of native replay terminal cells; these are not physical recordings.

## Pattern and Unicode

| Token | Required input |
|---|---|
| `9` | One ASCII digit, `0` through `9` |
| `A` | One extended grapheme cluster: a Unicode letter followed only by combining marks |
| `X` | One visible nonblank extended grapheme cluster; an emoji sequence can occupy multiple cells |
| Backslash | Escape the following whole grapheme as a literal |
| Other text | A printable, single-line, positive-width literal grapheme |

Optional slots `0/a/x`, alphanumeric/nonzero/hex/binary tokens `N/n/D/d/#/H/h/B/b`,
case directives `>`, `<`, `!` and the `;` blank suffix are unsupported. Escape such a
character to use it literally. The required `9` meaning follows
[Qt's inputMask reference](https://doc.qt.io/qt-6/qlineedit.html#inputMask-prop);
this smaller grammar does not implement Qt's blank-fill or optional-slot model.
There are no repetitions, alternatives, case changes or Unicode normalization.

Positions use LineEdit's real grapheme boundaries. A combining sequence or ZWJ
emoji occupies one slot; its UTF-8 bytes and terminal-cell width remain distinct.
Arrows, selection, clipboard and history never split a grapheme into artificial
mask slots. Unicode letters are classified by the existing vendored utf8proc
data, independently of the current locale.

The default `MaskLimits` are 4096 pattern bytes and 256 tokens, including literals.
Use `InputMask::compile(pattern, limits)` to share an immutable checked policy
with different bounds. Copy and move share that policy; both values remain usable,
including after self-move. Empty patterns and patterns containing only literals
reject. The ordinary editor defaults remain: `IMMEDIATE`, writable, text limits
4096 input bytes/4096 bytes per cluster/4096 graphemes/8192 cells, and history
128 combined groups/1 MiB. Configure editor limits/history through ordinary
settings; a mask does not relax them.

## Draft, source and history

The initial value defaults to empty. Empty is an explicit **unset baseline** for
initialization and direct external reset; it is not a complete required-mask
user candidate. Supply a complete formatted third argument when an initial value
is available:

```cpp
ui::maskedInput(code, "AA-9999", "AB-1234");
ui::maskedInput(code, "AA-9999", sharedStringState);
```

An external `ManagedState<string>` belongs to the receiving scene. Checked state
creation results are accepted directly and retain their original failure. An
explicit text override conflicts with an external model even when the text is
equal. No initializer silently overwrites that model.

`Ref<MaskedInput>` exposes the existing `text()`, `draftText()`, `committedText()`,
Undo/Redo, clear, focus and editing events. `MaskedInput` is a thin LineEdit
subtype with one draft, one source and one history. A checked named lookup as
`LineEdit` can observe the same object; no implicit Ref conversion is added.

On an unambiguous valid prefix, inserted literals join the data in the same
prepared history operation. Formatted paste does not duplicate separators.
Typing a literal from the mapped trailing separator run is a no-op when it cannot
be data for the next slot. For `9-/9`, scalar typing `1-/2` matches formatted
paste. A separator-shaped character in an `X` slot remains real input.
A separately entered scalar can extend the preceding editable grapheme across
a mapped literal run when the joined grapheme still matches that slot. For
`A-9`, typing `e`, U+0301 and `9` produces `é-9`; the caret stays after the
separators. This placement applies to a single scalar without a selection.
Wrong input such as `AB/1234` stays raw; the editor does not drop or reorder it.
Backspace/Delete cross mapped literal runs to remove the adjacent editable
grapheme. Unmappable drafts use ordinary deletion. Deleted separators are not
immediately reinserted. Undo/Redo restore exact text and selection snapshots
without reformatting; ordinary typing/deletion grouping still applies.

The expanded candidate must pass all text/history bounds before acceptance.
Invalid UTF-8, line separators, allocation failure or an exceeded bound rejects
the whole operation without changing draft, caret, history or source.
Semantically wrong well-formed input is instead an accepted visible draft.
Placeholder text is presentation only: it is never copied into the draft,
source, history or clipboard. An underscore entered in an `X` slot is real data.

`IMMEDIATE` publishes complete edits; `ON_COMPLETION` attempts publication on
Enter or blur; `EXPLICIT` uses explicit confirmation. An incomplete/wrong
confirmation reports `VALIDATION_FAILED`/`VALIDATION_REJECTED`. Clear leaves an
empty incomplete draft and retains the committed value. Escape adopts the latest
admitted source. A newer source revision conflicts with a dirty draft; it is
never rolled back. Read-only blocks user editing, cut/paste, clear and history;
copy/navigation and existing programmatic draft commands retain their contracts.

Arbitrary writers to a plain string Property can still publish invalid nonempty
text. The masked binding reports typed `SOURCE_NOT_ACCEPTABLE` before adopting
it, without normalizing, overwriting or fabricating a no-op receipt. The writer
must repair the source. `bindMaskedInput` and `syncMaskedInput` preserve the
owning `MaskFailure`; the legacy low-level `LineEditBinding::sync` maps to its
technical TreeError. Managed errors and operation results retain the full mask
cause with pattern/value byte positions and the original TextError when relevant.
Pattern and source failures are distinct from ordinary draft rejection.

## Semantic and asynchronous validation

A mask checks shape, not business meaning. For an existing editor recipe, pass
an explicitly typed field configuration:

```cpp
ui::formField("Code", ui::maskedInput(code, "AA-9999"),
  ui::FormFieldConfig{.validateAsync = checkCode});
```

The exact configuration type keeps the existing bare `{}` overload compatible.
Configure editor options/services on the supplied recipe: non-default
`config.editor` rejects with `INVALID_ARGUMENT` instead of being ignored.
Complete text uses the existing FormField synchronous rule and async publication
gate. Incomplete/wrong text starts no semantic worker; edits retire older intents.
A cancelled or stale result cannot publish an old candidate. A mask-rejected
candidate resets semantic presentation to `UNCHECKED`; editing completion still
reports validation rejection.

`onEditingFinished` reports the Enter or focus-loss boundary. When asynchronous
validation completes, FormField updates its validation presentation and may
publish the accepted value through its normal path; it does not emit a second
editing-finished event. Observe validation state to show the asynchronous result.
A message from the last completed validation may remain visible while a later
draft is edited or undone, until another validation updates it. See
[async field contracts](form-fields.md#form-field-async) for cancellation, source
conflicts and worker ownership.

## Resources, styles and sizing {#masked-input-resources}

```text
scene{MaskedInput#code{mask="AA-9999" text="AB-1234" placeholder="AB-1234" editMode=ON_COMPLETION width=16}}
```

The literal `mask` leaf is merged with the actual factory settings before mask
compilation and initial-source checks. Absent resource leaves preserve custom
factory presets. Invalid supplied leaves retain their source identity/path and
offset. Malformed resource literals retain parser/schema errors.
Normal editor limits/history/readOnly/placeholder/sizing properties remain
available. Password/no-echo combinations reject; masks provide no secret storage.

Selectors can target `MaskedInput`, inherited `LineEdit`, classes and IDs. Theme,
focus, selection, caret, frames and ordinary sizing reuse LineEdit behavior.
Mask compilation, source checks and formatting never run in layout or paint.
