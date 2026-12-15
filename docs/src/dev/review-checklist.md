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

Finding identifiers refer to the two review passes of pull request #159 (December 2026), to the round-4
findings of the maintainer on pull requests #159 and #161, and to the reviews of their corrections. The
review reports are not part of the repository: the [table at the end of this page](#finding-identifiers) says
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
- **A resource kept to bridge the display has a bounded release path.** When an acquire-before-release
  order retains memory under a budget, ask: if the retained resource is the only obstacle, what makes
  progress? Test it with a deterministic budget model: no release before N refusals, release only when
  it covers the shortfall and the GPU no longer uses it. (RS-04, R4-F04)
- **A credit shared by several consumers says who makes progress when another consumer spends it
  all.** Give the consumer that waits its own pool, or reserve the credit for the item it waits on.
  Test the waiting consumer while the others saturate the pool: frequent re-arms with a large item
  to baseline, an item rewritten every cycle. (R4B-01: content verification stalled behind a 4 MiB
  image re-baselined at every save)
- **A process-wide flag set on behalf of an actor has an end for every way that actor stops acting:**
  success, giving up, losing its input (producer gone), becoming passive (hidden, paused), failure,
  destruction, plus a time bound. Each end gets a test with a bystander that would be harmed. (R4V-01)
- **Every documented condition of a release rule has a mutant-killing test, including the ones that
  "cannot happen" in the current call order:** copy pending, what is displayed, contention. (R4V-02)
- **A time bound on a shared mark is enforced by the reader,** never only by the owner's next update: owners
  can stop being updated. (R4V2-01)
- **A test model computes its inputs exactly as the production call site does,** including the order
  relative to the attempt. Otherwise the model can clear state that production keeps, and a mutant survives.
  (R4V2-02)
- **A "blocked until the next event" flag set after a failure checks whether that event already
  happened during the failed operation.** Capture a generation when the work is taken and compare it on
  failure; an unconditional `blocked = true` loses a wake-up that arrived meanwhile. (R4-F02)
- **A delta is applied to the state it was computed against.** A patch built as "what differs from
  state A" and applied to a scene that holds state B keeps the values of B wherever A and the wanted
  state agree. Build the delta against what the target holds now, or send the complete state.
  (V2R-01)
- **A rule that counts "events during an operation" says which threads produce events.** Work that a
  callback does on the worker thread is part of the operation, not concurrent with it. Treating it as
  concurrent lets a callback re-arm its own retry. Test with a callback that triggers the event on
  every failure. (R4A-01)
- **When a fix adds a retry condition, re-read which public calls the callbacks may make.** The header
  forbade only `Flush()` and destruction in callbacks, so `SubmitLatest()` from a callback was a
  supported path that no test covered. (R4A-01)
- **A recovery that releases resources releases the cheapest sufficient level first.** List every
  superseded level (never drawn, drawn), and check that what is visible goes last. (R4A-03)
- **A counter of consecutive events is keyed to what it counts.** Each reset (success, a different event,
  a different subject, a long gap) gets a test that fails when that reset alone is removed. (R4A-04)
- **A status text is a function of the state it describes.** Test it in the state reached by the
  failure path, for example a release followed by a failed retry. (R4A-05)
- **Decisions are kept out of platform-only glue.** When the logic sits in `#ifdef _WIN32` code, move the
  choices behind a small interface, keep the platform side to forwards, and mutate each choice once.
  (R4A-06)
- **A test hook never identifies an OS object by a handle value that can be reused.** Hook the close too.
  (R4A-02)
- **A refusal that only a send can clear must wake a blocked retry.** Every early `return false` in a
  submission path is checked against the worker's wait predicate: if the condition causing the refusal
  can only change after a send, the refusal must unblock the retry, at most one attempt per refusal.
  (R4D-01)
- **A flag "blocked until the next submission" is cleared by every outcome of a submission, not only by
  acceptance.** Test each outcome (accepted, refused, made from a callback) against a persistent failure
  and against a recovery. (R4D-01)
- **Applying a test-hygiene rule means applying it to the whole file.** When a rule such as "an
  always-failing transport has a runaway guard" or "a spin wait has an iteration bound" is added, grep the
  existing tests of the file for `return false;` transports and `while`/`wait_for` polls in the same
  change. (R4D-04)
- **A `condition.wait_for` whose predicate reads state that no one notifies on is a poll.** Replace it with
  a bounded spin, or with a notification from the event itself. (R4D-04: `CheckStopDuringSend` waited 1 s
  for `!IsReady()`.)
- **Recovery that is local to one actor is checked against holders that do not retry.** For every resource
  that only its owner can release, ask who releases it while the owner is passive (hidden, paused,
  disconnected). Test it with a passive holder. (R4D-02)
- **A two-level release rule has one test per interval of the shortfall:** at most U, between U and U + D,
  and above U + D. (R4D-03)
- **A status text promises nothing that depends on another state.** "until memory is available" is false
  after Stop; test the text in every state that produces it. (R4D-05)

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
- **A background cost is measured before and after, per cycle and per arm**, with the tree sizes and
  file sizes stated. A "re-read everything" step triggered by every save is reviewed against the
  revisions the caller already holds and the baselines the watcher already holds. (R4-F05, R4E-01)
- **A re-arm keeps every reference it can, and never hides a change the user was not told about.** A
  path still watched keeps the watcher's own reference when the caller has no revision for it; taking
  the disk at the re-arm adopts an edit made meanwhile. A change the watcher adopted but did not
  deliver (not collected yet, or seen by a cycle the re-arm discards) is reported again. Test the three
  orders: edit then save; change detected, not collected, then save; change seen by the cycle the save
  interrupts. Test them on both detection paths (metadata, content) and across two saves in a row, and
  test that an explicit "forget" is honoured when the next hand-over replaces it before the worker takes
  it, and that it is honoured once only: the next file set is watched and the next save keeps references
  again. A flag tested only by an absence ("no report") passes when the feature stops working.
  (R4E-01, R4V-03, R4V-04, R4V2-03)
- **A round-robin cursor survives a re-arm of its set** when re-arms can come more often than one full
  sweep. Test it with re-arms at a period shorter than the sweep. (R4-F05)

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
- **A per-cycle byte budget with a "first item always allowed" exception bounds
  `max(budget, largest item)` per cycle and gives no average bound.** A credit that replaces it bounds
  the average but needs a progress rule (see "A credit shared by several consumers"). State which
  bound holds, and test the average over many cycles. (R4-F05, R4B-01)
- **A documented latency separates the guarantee from the typical value.** Quote the worst case the
  code guarantees, with its full condition, and label measured or typical figures as such. Pin the
  typical pace in a test too, so that a halved throughput turns it red while the loose bound still
  holds. (R4B-02, R4B-05)

## Tests

- **Each mechanism a documented guarantee rests on has a test that fails when that mechanism alone is
  removed.** List the mechanisms next to the guarantee (one cursor resume per cursor, the wait at the
  cursor, the credit cap, the read limit, the same-cycle new reference) and mutate each once: a suite
  that stays green under a mutation does not protect that mechanism. (R4E-02, R4E-03)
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
- **A test whose transport or resource always fails counts attempts and stops a runaway loop**, and
  every `while` that waits for a state has an iteration bound. A busy-loop or never-reached-state
  mutation must turn the test red, not hang the suite. (R4-F02, R4-F04)

## Documentation

- **A figure in the user documentation can be reproduced from the repository.** Name the benchmark that
  produced it and the build, and say whether it is a median, a maximum or a worst case, over how many
  samples. A figure measured with a scratch program outside the repository is not documentation. (R4E-04)
- **A commit that changes a behaviour updates every text that describes it**, including dated
  engineering notes, which get a "superseded by" line instead of a silent contradiction. The line goes
  on each stale statement: a banner at the top of a section does not mark the numbers in a table row
  or a paragraph elsewhere. Grep the old numbers. (TD-01, R4B-03)
- **A Doxygen block inserted above an existing declaration is checked for what it now attaches to.**
  (TD-12)
- **Every public header added by a change carries `@file`, and every function `@param` and
  `@return`.** (TD-12)

## Finding identifiers

Prefixes: `RS` runtime and stream, `ED` editor, `AP` API LEVEL 1 pipeline, `TD` tests and documentation
(first review pass); `V2R` and `V2E` are the second pass, on the corrections of the first. `R4-` marks
the round-4 findings of the maintainer on pull requests #159 and #161; `R4A-`, `R4B-`, `R4C-`, `R4D-`
and `R4E-` mark the findings of the independent reviews of the round-4 corrections, one letter per review
report; `R4V-` marks the findings of the verification of the round-4 fixes, and `R4V2-` those of the
second verification, of the fixes of the `R4V-` findings.

| Identifier | Finding |
| --- | --- |
| RS-01 | The debug preview lost a text decoration when it was the only difference from the authored primitive |
| RS-02 | Decoration geometry jumped by a fraction of the font size for fonts whose capital fills the glyph cell |
| RS-03 | Underlines and strikethroughs were drawn at wrong heights beyond 16 text lines |
| RS-04 | A stream could stay unavailable forever after a reconfiguration when its own retained generation blocked the replacement (fixed in code by R4-F04; the Windows hardware run of `ExternalStreamRetainedGenerationStarvation`, labelled `gpu;local` and excluded by the CI, is pending) |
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
| R4-F02 | A batch submitted during a failed send stayed pending until a third submission; `Flush()` returned without sending it |
| R4-F04 | Same as RS-04, fixed in code with a bounded release of the idle retained generation; Windows hardware run pending |
| R4-F05 | The asset watcher re-hashed up to 512 unchanged files every second and re-read the whole tree after every save |
| R4B-01 | The byte credit introduced by R4-F05 was also spent by baselines: frequent saves with a large image stalled content verification |
| R4B-02 | The handbook presented typical watcher latencies as the guarantee, with an incomplete condition |
| R4B-03 | The dated correction record kept the old watcher budgets under a banner placed at the top of another section |
| R4B-05 | Watcher latency tests were several times looser than the real pace, and no test re-armed files without a revision |
| R4E-01 | Every re-arm dropped the watcher's reference of files without a revision: an image edit followed by a Save was adopted silently, and every Save re-read every image |
| R4E-02 | No test failed when the metadata cursor restarted at each re-arm, or when the verification skipped a file it could not afford instead of waiting for it |
| R4E-03 | No test failed when the credit cap, the read limit or the same-cycle new reference was removed |
| R4E-04 | The handbook's watcher figures came from a program outside the repository, typical values were sample maxima, and the editor-thread cost of a Save was not stated |
| R4E-05 | The checklist used prefixes it did not define and still described itself as covering two review passes |
| R4V-01 | The starving count outlived the last reservation attempt: hidden streams gave their image away while no stream waited for memory |
| R4V-02 | Three conditions of the hidden-stream yield rule survived mutation |
| R4V-03 | No test failed when a content-only change, or a change across two saves, lost its "not delivered" mark |
| R4V-04 | Documentation drift: after R4E-01, a stale lifecycle row and handbook sentence and a `Clear()` contract that held only in one thread order; in the stream handbook, the release rule of a hidden stream stated too narrowly and the image of a resumed stream stated wrongly; in the generated API page, a refused widget batch said to be accepted again while the woken retry was still in flight; a stray blank line in this checklist |
| R4V2-01 | The starving mark of a stream expired only in that stream's own update, so it outlived a stream that stopped being updated |
| R4V2-02 | No test failed any more when a successful reservation no longer ended the starving mark |
| R4V2-03 | The forget of `Clear()` was pinned only by an absence: a watcher that forgot at every later Save, or watched nothing after `Clear()`, passed every test |
| R4V2-04 | Wording drift in the stream recovery header, the stream handbook, the watcher `Watch()` contract after `Clear()` and the R4V-04 row of this table |
| R4A-01 | A send or error callback that submitted on every failure turned the F02 retry into an unbounded loop; `Flush()` did not return |
| R4A-02 | A hardware test hook identified a device by a handle value the driver can reuse |
| R4A-03 | Stream recovery dropped the displayed generation where releasing the undisplayed one sufficed |
| R4A-04 | The stream refusal streak was not tied to one reservation and carried into the next reconfiguration |
| R4A-05 | The stream status still said the retained image was valid after it had been released |
| R4A-06 | Stream recovery decisions sat in Windows-only code that no Linux test exercised |
| R4D-01 | A submission refused by the widget limit never woke a blocked retry; after an outage nothing was sent again |
| R4D-02 | A hidden or paused stream kept two generations after a resize and could starve another stream |
| R4D-03 | No test pinned when the undisplayed stream generation is released first |
| R4D-04 | Older always-failing publisher tests spun until the ctest timeout under a generation mutant |
| R4D-05 | Stream status texts promised states that did not hold after Stop |
