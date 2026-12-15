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

Finding identifiers refer to the two review passes of pull request #159 (December 2026). The review
reports are not part of the repository: the [table at the end of this page](#finding-identifiers) says
in one line what each identifier was.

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
- **A limit visible to the author is documented where the feature is documented**: the reference
  page, the Doxygen of every public member that carries the feature, and the tooltip that offers it.
  (RS-03, V2R-04: the 16-line limit of underline and strikethrough was first stated in one page only)
- **A count is taken over the same bytes that are measured and drawn.** A `std::string` may hold a NUL
  character; everything that goes through `c_str()` stops there. Counting lines or glyphs over the
  whole string while the text is measured as a C string gives a count that does not match the
  measure. (V2R-02)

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
  is now retained longer. (RS-04; that finding is still open: it was rated plausible and needs a run on
  GPU hardware to be confirmed or fixed)
- **A delta is applied to the state it was computed against.** A patch built as "what differs from
  state A" and applied to a scene that holds state B keeps the values of B wherever A and the wanted
  state agree. Build the delta against what the target holds now, or send the complete state.
  (V2R-01)

## Editor: files, rename and Undo

- **An operation that rewrites files on disk outside the Undo history clears or rebases every copy
  of the previous state**: the Undo and Redo history, and the crash-recovery snapshot on disk, which
  the autosave wrote up to 30 seconds earlier. Otherwise Undo followed by Save, or **Recover** after
  an abnormal exit, writes the old state back over a project that other files already reference by
  the new names. For each such operation, list where the document is copied (history, snapshot,
  clipboard, kept plans, caches) and say what happens to each copy. (ED-01, V2E-01)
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
  action. Check every popup that shows a plan, not only the ones a finding names. (ED-05, V2E-04:
  the page import review still scanned on every frame)
- **A result kept between frames is refreshed by everything it depends on, and compared before it
  is executed.** A plan keyed by the request alone goes stale when the disk changes: give it an
  explicit refresh (a Rescan control, the application window regaining focus), and compare the plan
  computed at the confirmation with the plan displayed. When they differ, display the new one and
  write nothing. Test both directions: a refusal that must go away, and a write set that grew.
  (V2E-03)
- **Every consumer of a bounded result handles "incomplete".** When a scan gets a budget, grep every
  caller: each one refuses with the reason given by the scan, or marks its own output as incomplete.
  "Not found" after a scan cut short is not "absent". (V2E-04: page import reported a missing
  template, usage highlight reported an unused one)

## User interface (ImGui)

- **A user-provided string is never an ImGui label, nor an ImGui string identifier.** `##` hides the
  rest of the text and `###` merges item identifiers, so two rows can become one and a row can become
  unclickable. `PushID(const char*)` and `BeginPopupContextItem(const char*)` hash with the same rule:
  with identifiers `Left###Panel` and `Right###Panel`, a context menu opened on one row acts on the
  other. Scope the row by an index or by a hash that has no such rule, and draw the text separately
  (`TextUnformatted`, or the format argument of `TreeNodeEx(id, flags, "%s", text)`). Review every
  `Selectable`, `TreeNode`, `MenuItem`, popup id and combo preview fed with an identifier or a name,
  in every panel that lists the same objects, and test with names containing `##` and `###`. (V2R-03:
  parent picker of the widget inspector, then the **Place in** selector and the sidebar container tree)
- **Two controls in one scope never share a label.** (ED-02)
- **A modal popup does not stop a global shortcut.** A shortcut routed globally, or read from the
  platform layer beside ImGui, acts on the document behind an open dialog. Every shortcut that changes
  the document, the selection or the files goes through one tested predicate on "a text field has the
  keyboard" and "a popup is open", read before the chord is evaluated on each input path. (V2E-03)

## Boundaries: ABI and limits

- **Each optional `struct_size`-guarded tail has two boundary tests per structure.** First, a size
  equal to the offset of the tail, with hostile content in the tail: the tail must not be read.
  Second, one byte less. For the first optional tail of a structure that size is below the mandatory
  part and the structure must be rejected. For a later tail it means "previous layout": the earlier
  tails are still honoured and only the tail under test is not read. (TD-10, V2R-05)
- **A test that names a capacity hits N and N + 1 with exact expectations** and fails when the
  constant changes. When a limit is redesigned, re-read the tests that mention the old one. (TD-16)

## Tests

- **A regression test fails when the fix is reverted.** Prove it once by reverting the fix or breaking
  the implementation locally, and say so in the pull request. A test that starts from the expected end
  state cannot fail: a "transactional" test starts from a state where a non-transactional
  implementation leaves a trace. Break the implementation the way it would plausibly be written
  wrong: a "replaces" test proved against a non-assigning insert still passed against a merge, because
  its only stale entry was removed by a later pruning step. (TD-02, TD-03, TD-07, V2E-05)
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

## Finding identifiers

Prefixes: `RS` runtime and stream, `ED` editor, `AP` API LEVEL 1 pipeline, `TD` tests and documentation
(first review pass); `V2R` and `V2E` are the second pass, on the corrections of the first.

| Identifier | Finding |
| --- | --- |
| RS-01 | The debug preview lost a text decoration when it was the only difference from the authored primitive |
| RS-02 | Decoration geometry jumped by a fraction of the font size for fonts whose capital fills the glyph cell |
| RS-03 | Underlines and strikethroughs were drawn at wrong heights beyond 16 text lines |
| RS-04 | A stream could stay unavailable after a reconfiguration under a tight memory budget (plausible, open, needs a hardware run) |
| AP-01 | Client-side coalescing discarded a decoration change of a dynamic reticle sent once |
| AP-03 | The contract said a non-text primitive ignores decoration flags; the runtime failed the command |
| AP-04 | A positioned widget insert reported success although the instance was not on the drop point |
| AP-05 | The placement of the widget inspected before leaked into a root widget given its first parent |
| ED-01 | The Undo history survived a global rename: Undo then Save wrote the old names back |
| ED-02 | A time primitive got a second "Thickness" control after a block was inserted before an `else` |
| ED-05 | The rename reviews scanned the asset tree on every frame, without bound, possibly from a drive root |
| ED-07 | "Keep editing" followed by a global rename reported the same external edit again |
| TD-01 | A dated correction record contradicted the code after a later commit |
| TD-02 | Regression tests of a delete shortcut did not exercise the dispatch that was fixed |
| TD-03 | "A planned file with nothing to rewrite fails before any write" had no test |
| TD-04 | The revision bookkeeping of the editor had no test |
| TD-06 | Four corrections were protected only by tests the hosted CI never runs |
| TD-07 | Two "transactional" tests could not fail on the property they named |
| TD-08 | A performance property was asserted with a wall-clock timer |
| TD-09 | "Undo" assertions tested the protocol executed by the test, not the editor |
| TD-10 | The size guard of a new tail field of the widget editor ABI was untested |
| TD-12 | A Doxygen block inserted above a declaration attached to the wrong entity; a new public header lacked `@file` |
| TD-16 | Test hygiene: a capacity test below the capacity, `memcmp` on a padded struct, one error string for two cases |
| V2E-01 | The crash-recovery snapshot written before a global rename survived it: Recover restored the old names |
| V2E-03 | The plan kept by a rename review went stale: a refusal stayed after its cause was fixed, and the executed plan could differ from the reviewed one |
| V2E-04 | Page import and usage highlight read a truncated asset index as a complete one |
| V2E-05 | A "load replaces" test passed against a load that merges; five decisions rested on call sites no test reaches |
| V2R-01 | A draft patch built against the authored reticle was applied to a preview scene holding live values |
| V2R-02 | Line breaks were counted over a `std::string` holding a NUL while the text was measured as a C string |
| V2R-03 | The fix for authored text used as ImGui labels was applied to one selector and not to its siblings |
| V2R-04 | A limit stated in the reference page was missing from the public headers and the tooltips |
| V2R-05 | This checklist cited identifiers that resolved to nothing, and one check was worded for the first ABI tail only |
