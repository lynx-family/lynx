# Editing behavior for Lynx `<input>` and `<textarea>`

- **Status** · Proposal for discussion
- **Scope** · Native Android, iOS, and HarmonyOS controls
- **Related work** · [Input sources and rejected edits in #12055](https://github.com/lynx-family/lynx/pull/12055)

## Introduction

Apps should be able to predict the text, selection, and events that result
from an edit on any of the three platforms.
Use HTML text controls as the baseline and specify where Lynx needs its own
rules. This proposal asks for agreement on the goals and the order of work.
It leaves all existing APIs and defaults in place.

### Motivation

Select the middle digit of `123`. Pressing Backspace should leave `13`.
Now try replacing the same digit with `x` in a field that accepts only digits.
Both operations can reach a native callback with an empty replacement.
Treating both as deletion loses the selected digit.

The same ambiguity affects events. A paste that leaves the text unchanged
may produce no change callback. If the control still considers the next
callback part of that paste, it can misclassify a later cut or even restore
the text the user just cut.

### Glossary

- A **write** replaces the entire value at the app's request. A **user edit**
  acts on a range, which may be empty.
- A **selection** is a half-open range `[start, end)` in UTF-16 code units.
  Equal offsets describe a caret.
- A **logical line** ends at an explicit line break or the end of the value.
  A **visual line** also depends on the font and available width.
- **Composition** is the input method's provisional edit before commit or
  cancellation.

## Goals

1. Keep app writes, user edits, and selection changes independent. An app
   should be able to reflect state back into a field without an input loop.
2. Protect text outside the edited range. Keep composition and selection
   usable when a filter or a limit rejects part of an edit.
3. Separate display size from content limits. Reflow after a resize or a
   font change must never delete existing text.
4. Share behavior and acceptance cases across platforms. Keep native editing,
   accessibility, and input method support. A shared editor engine is out of
   scope.

## Web baseline and proposed Lynx behavior

| Area | Web baseline | Direction for Lynx |
| --- | --- | --- |
| App writes | Assigning [`value`][value] does not fire [`input` or `change`][events]. A changed text value moves the caret to the end. An identical value preserves selection. | Aim for silent writes. An explicit `cursor` takes precedence and is bounded by the final value. Keep existing `setValue` behavior until a migration is approved. |
| Length and selection | [`maxlength`][length] constrains user editing. It does not truncate script assignments. [Selection offsets][selection] count UTF-16 code units. | Use the same units for length and offsets. Evaluate changing programmatic truncation separately from event delivery. |
| Text filtering | HTML [`pattern`][pattern] validates the whole value. HTML [number inputs][number] do not support text selection or `maxlength`. | Treat `input-filter` and selectable numeric text as Lynx extensions. Apply the same rules to keyboard commits and paste. |
| Lines | The [textarea API value][textarea] normalizes CRLF and CR to LF. Soft wrapping leaves that value unchanged. `rows` controls visible height. | Prefer height and scrolling for display. Preserve existing `maxlines` behavior while we identify callers that require a hard content limit. |
| Editing events | The [Input Events draft][editing] distinguishes insertion, paste, deletion, and composition. | Preserve the existing `inputType` values `normal` and `paste`. Classify an explicit native paste as paste. Text length alone cannot identify its origin. |

### Proposed rules for user edits

1. Keep the original range and distinguish an explicit deletion from an
   attempted insertion. Let the input method maintain provisional text
   during composition. Apply the committed edit to the original range.
2. Normalize line breaks for the control, then apply the type and
   `input-filter` rules. Reserve space for the unchanged prefix and suffix.
3. Accept the longest prefix of the filtered insertion that fits the
   remaining length and applicable line limits. Never split a UTF-16
   surrogate pair. If a visual limit applies, measure the whole candidate
   including the suffix and shorten only the insertion.
4. If none of a nonempty insertion fits, preserve the text and selection.
   This is a proposed Lynx safeguard. HTML leaves the exact handling of an
   overlong replacement to the browser. A deliberate deletion still works.
5. After a successful replacement, place the caret after the accepted text.
   Report the final value and selection together. End the paste operation
   even if the value did not change. A delayed caret update must respect
   any newer edit or selection.

## Acceptance cases for review

These are proposed outcomes for focused controls. The two write cases
compare the current compatibility requirement with the proposed direction.
The other cases apply independently of that decision.

| Initial state | Action | Expected observation |
| --- | --- | --- |
| `123`, select `2`, digits only, `maxlength=3` | Commit `x4` from the keyboard, then repeat from the same initial state via paste | Both yield `143`, caret 2. Each emits one `bindinput`, with `normal` and `paste` respectively. |
| `123`, select `2`, digits only | Commit `x`, then press Backspace | Rejection preserves `123` and the selection with no input event. Backspace yields `13`, caret 1. |
| `123`, select `2`, plain text, `maxlength=3` | Insert 😀 | Keep `123` and the original selection. Only one UTF-16 unit is available. |
| `123`, select `2` | Paste `2`, select it again, then cut | The cut leaves `13` and reports `normal`. No later callback restores `2`. |
| `a\nbc`, select `[1, 3)`, two lines, ample width | Paste `x\ny\nz` | Keep `ax\nyc`, caret 4. The replaced LF no longer consumes a line. |
| `abcXYZ`, select `b`, narrow field with a hard visual limit | Paste a long line followed by a newline | Retain `a` and `cXYZ`. If nothing fits, retain `b` and its selection too. |
| `123`, select `2`, `maxlength=3` | Compose `ni` and commit `你` in separate steps | End with `1你3`. Composition ends without a duplicate commit. Cancellation instead restores `123`. |
| `123`, select `2` | Write `123` without a cursor, then write it with cursor 0 | Both behaviors preserve the selection on the first write and move only the caret on the second. Neither write emits `bindinput`. |
| Empty, `maxlength=3` | Write `12345` | Existing behavior truncates to `123` and reports the change. The full web target keeps `12345` silently. Review these two differences independently. |

## Decisions requested

1. Should silent writes and bypassing user input limits be independently
   adoptable? Which callers depend on each existing behavior?
2. Should Lynx guarantee that a fully rejected insertion preserves the
   selection, even where browser behavior varies?
3. Which uses of `maxlines` require a hard limit on logical or visual lines?
   Which only need a bounded, scrollable control?
4. If app writes can be silent, which use cases still need a separate
   `source` field beyond the existing `inputType`?

## Execution plan

| Step | Deliverable | Exit criteria |
| --- | --- | --- |
| 1. Record current behavior | A matrix for both controls on Android, iOS, and HarmonyOS. Record OS, keyboard, initial selection, final value, selection, and ordered events. | Every case above has a result or an explicit platform limitation. Include rapid writes, a paste followed by a new selection, and a resize. |
| 2. Agree on expectations | Review the matrix with platform maintainers and app authors. Classify each difference as a defect, an intentional extension, or a migration. | Each accepted case has one expected outcome per supported behavior. Remaining decisions are recorded before changing defaults. |
| 3. Fix independent defects | Add regression coverage and submit focused fixes for text loss, stale selections, and misclassified edits. | Run the same scenarios on all three platforms, including a real input method and native paste. Existing write behavior remains covered. |
| 4. Evaluate migration | Document affected callers, the adoption mechanism, and the rollback path for each approved behavior change. | Verify legacy pages and opted-in pages separately. Update the public docs and types alongside any future API change. |

### Compatibility and rollback

Silent writes can break pages that update their model from `bindinput`.
Removing truncation can let longer values reach storage. Before opting in,
apps would update their model at the write site and validate programmatic
values explicitly. Keep legacy defaults available so an app can revert
each adopted change. Stop rollout on text loss, stale selection, or a
missing or duplicate committed edit.

Start the compatibility review with the existing [Android write tests][android],
[iOS write tests][ios], [HarmonyOS event handling][harmony], and the public
[`input`][input-types] and [`textarea`][textarea-types] declarations.
This plan introduces no flag, release commitment, or new event field.

[value]: https://html.spec.whatwg.org/multipage/input.html#dom-input-value
[events]: https://html.spec.whatwg.org/multipage/input.html#common-input-element-events
[length]: https://html.spec.whatwg.org/multipage/form-control-infrastructure.html#attr-fe-maxlength
[selection]: https://html.spec.whatwg.org/multipage/form-control-infrastructure.html#textFieldSelection
[pattern]: https://html.spec.whatwg.org/multipage/input.html#attr-input-pattern
[number]: https://html.spec.whatwg.org/multipage/input.html#number-state
[textarea]: https://html.spec.whatwg.org/multipage/form-elements.html#the-textarea-element
[editing]: https://www.w3.org/TR/input-events-2/
[android]: ../android/lynx_xelement/lynx_xelement_input/src/androidTest/java/com/lynx/xelement/input/SetValueTest.kt
[ios]: ../darwin/ios/lynx_xelement/input/LynxUIInputUnitTest.m
[harmony]: ../harmony/lynx_xelement/input/ui_base_input.cc
[input-types]: ../../js_libraries/types/types/common/element/input.d.ts
[textarea-types]: ../../js_libraries/types/types/common/element/textarea.d.ts
