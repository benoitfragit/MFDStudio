# Review Checklist

This page is the memory of the review process. [`AGENTS.md`](https://github.com/benoitfragit/MFDStudio/blob/master/AGENTS.md)
states the rules; this list records where defects were actually found, as checks concrete enough to
apply to a diff.

How it is used:

- Read it before reviewing a change and before committing one.
- Every confirmed review finding adds one check or sharpens an existing one, in the same pull request
  as its fix. A finding that teaches nothing new is not added.
- A check names the finding that taught it, so the example stays findable.
- A check that a tool now enforces is removed and replaced by a pointer to the tool.

Finding identifiers refer to the review of pull request #159 (December 2026).

## Control flow and state

- **Inserting a block after an `if` re-pairs the following `else`.** When a statement is added between
  an `if` and its `else`, re-read which condition now owns the `else` and what every primitive kind
  gets on each branch. (ED-02: a `time` primitive gained a second "Thickness" field.)
- **A struct that outlives one selection is filled completely on every path.** Inspector drafts and
  scratch buffers must be reset from a default value, or written field by field, including on the
  path where the looked-up item does not exist. Search for fields assigned only inside the loop that
  finds something. (AP-05)
- **A function that reports "done at X" reads the result back.** Never assume the frame of reference
  stays still after a mutation: a parent can resize, rescale or scroll with its content. Compare the
  resolved state with the request before returning success. (AP-04)
- **A documented "either X or nothing" is tested where X is impossible**, not only on the nominal
  geometry. (AP-04)
- **An iterative correction has an explicit iteration bound, a zero-step exit and a non-finite exit**,
  and a test on an input that never converges. Check the bound once by raising it and watching the
  run time grow. (AP-04)

- **A guard written for one spelling of a hazard is checked on every branch that returns the same
  kind of value**, and tested with the neighbouring spellings. (ED-05: the scan root guarded
  `X:\main.json` but not `X:\windows\main.json`.)
- **`f(x)` and `x` are never two arguments of one call when `f` modifies `x`.** The evaluation order
  is unspecified; use two statements. (found in a test of this pass, by a mutation that stayed green)

## Numbers and geometry

- **Validate in source units, then scale and clamp.** An exact comparison on a scaled `float`
  (`value * scale <= bound`) fails by one rounding step at some sizes only. Validate integers or font
  units first. Test with a sweep of non-integer sizes, never with round values alone. (RS-02)
- **A count clamped for storage is not the count used for spacing.** Keep the unclamped value for
  every formula that derives a step from it. A test of a clamp asserts positions, not only that the
  values are finite. (RS-03)
- **A limit visible to the author is documented where the feature is documented.** (RS-03: the
  16-line limit of underline and strikethrough)

## Commands, patches and the client pipeline

- **A field added to a patch struct is added to every "is this patch empty?" test.** Grep the chains
  of `has_value() ||` that enumerate sibling fields and prefer the shared `IsEmpty...` helper. The
  debug preview replay is a stage of the pipeline like the others. (RS-01)
- **"Ignored" in a contract is a claim about the return value.** Check what the command returns when
  nothing else applies and pin it with a processor-level test in both transaction modes. (AP-03)
- **Per-field deltas and "newest replaces pending" do not combine.** Every coalescing path (merge of
  a pending batch, retry after a failed send, coalescing inside one batch, bulk commands) needs a test
  with a field that is sent once, such as a flag or a text, on the retry path and on the busy-worker
  path. (AP-01)
- **A reordering of acquire and release is reviewed against the memory budget** of the resource that
  is now retained longer. (RS-04)

## Editor: files, rename and Undo

- **An operation that rewrites files on disk outside the Undo history clears or rebases that
  history.** Otherwise Undo followed by Save writes the old state back over a project that other files
  already reference by the new names. (ED-01)
- **Bookkeeping that decides what the user is told is a pure function with unit tests**, not lines
  inside `EditorApplication`. This applies to revision maps, rename plans and delete routing. A test
  of a helper only protects a fix when that helper is the single decision point. (ED-07, TD-02, TD-04)
- **State handed between two owners has a rule for each event that makes one side stale.** The
  editor's file revisions and the watcher's baselines must agree on who is right after a reported
  change, a failed save and a partial write. (ED-07)
- **Widening a scanned root needs bounds in the same change**: never a filesystem root, a budget on
  the number of files, a bound on the size of one parsed file, and an "incomplete scan" result instead
  of a silent stop. (ED-05)
- **Popup code that runs every frame does no file I/O.** Compute once per change of the request,
  keep the result in the popup state, and compute once more at the moment of the irreversible
  action. (ED-05)

## User interface (ImGui)

- **A user-provided string is never an ImGui label.** `##` hides the rest of the text and `###` merges
  item identifiers, so two rows can become one and a row can become unclickable. Use an index-based id
  scope and draw the text separately. Review every `Selectable`, `TreeNode`, `MenuItem` and combo
  preview fed with an identifier or a name, and test with names containing `##` and `###`.
  (parent picker of the widget inspector)
- **Two controls in one scope never share a label.** (ED-02)

## Boundaries: ABI and limits

- **Each optional `struct_size`-guarded tail has two boundary tests per structure**: size equal to
  the offset of the tail with hostile content in the tail, and one byte less, which must be rejected.
  (TD-10)
- **A test that names a capacity hits N and N + 1 with exact expectations** and fails when the
  constant changes. When a limit is redesigned, re-read the tests that mention the old one. (TD-16)

## Tests

- **A regression test fails when the fix is reverted.** Prove it once by reverting the fix or breaking
  the implementation locally, and say so in the pull request. A test that starts from the expected end
  state cannot fail: a "transactional" test starts from a state where a non-transactional
  implementation leaves a trace. (TD-02, TD-03, TD-07)
- **Ask of every regression test: which single line, if reverted, turns this red?** If the answer is
  a helper the fixed function does not call, the test is decoration. (TD-02)
- **A test that executes itself the protocol it claims to verify proves nothing about the production
  handler.** Name a test after the assertion that can fail; a name that says the opposite of its
  `EXPECT` hides a contract error. (TD-09, AP-03)
- **No wall-clock assertion.** Protect complexity with a deterministic work counter. (TD-08)
- **No `memcmp` on a padded struct, and one error string per negative case.** (TD-16)
- **Tests that the hosted CI excludes are listed in the pull request with where they were run.** The
  `*-ci` test presets exclude the labels `gpu` and `local` and every `CanvasTextRenderTests` case.
  (TD-06)

## Documentation

- **A commit that changes a behaviour updates every text that describes it**, including dated
  engineering notes, which get a "superseded by" line instead of a silent contradiction. (TD-01)
- **A Doxygen block inserted above an existing declaration is checked for what it now attaches to.**
  (TD-12)
- **Every public header added by a change carries `@file`, and every function `@param` and
  `@return`.** (TD-12)
