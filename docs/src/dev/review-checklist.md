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

Finding identifiers refer to the two review passes of pull request #159 and to its adversarial stress
pass (December 2026), to the round-4 findings of the maintainer on pull requests #159 and #161, and to
the reviews of their corrections. The `HUD-` identifiers come from the two independent reviews of the HUD
showcase rework. The review reports are not part of the repository: the
[table at the end of this page](#finding-identifiers) says in one line what each identifier was.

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
- **Fuzz seeds: one random draw per statement.** Two draws in the arguments of one call, or in one
  expression, are evaluated in an unspecified order, so a "fixed seed" gives other inputs on MSVC, Clang
  and GCC and a printed figure cannot be reproduced. Draw into named locals first. (R4V4-05)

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

- **Two views of one direction are tested against each other.** When a symbol is placed by bearing and
  another by rotation, assert that they agree for several headings, including one that is neither 0 nor
  180 degrees; runtime rotations are counterclockwise. (LH-01: the HSD compass turned against its
  steerpoints)
- **A new dynamic symbol is a new strobe candidate.** The strobe captures the nearest dynamic reticle of
  any template. When one is added to a page, check what captures it and test the capture with the new
  symbol on top of an old one. (LH-03)
- **A control is read back from the component that owns it.** A UI copy that is only pushed drifts as soon
  as the owner refuses or normalizes a value. (LH-04)
- **A mode that hides controls is tested from every display state that filters its data.** (LH-05: air
  combat entered from the expanded display kept a target that the expansion hid)
- **Every boxed or toggled legend has a consumer.** Search the reader of the flag, not only its writer.
  (LH-06)
- **A wrapped clock drives only quantities whose period divides it.** Otherwise wrap the quantity itself, and
  step a test past the wrap. (LH-07)
- **Text authored in JSON reaches generated source code.** Every character that JSON accepts, including a
  line feed, is escaped for the target language and covered by a generator test. (LH-02)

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
- **A coalescer folds deltas within one lifecycle only.** A removal (or any command that ends an
  instance) is a barrier: the commands before it and after it address different instances, so
  "latest wins" across it changes the result. Check both directions: removal then recreation must keep
  the removal ahead of the recreation, and creation then removal must not leave a removal of an
  instance the runtime never received (a refused command rolls back its whole batch). Protect the
  coalescer with a property test that applies the coalesced batches and the submitted frames one by one
  to a real runtime under random busy, failed and successful sends, and compares the end states. A test
  that asserts "the earlier command is not sent" is a red flag here. (R4-F01)
  - The lifecycle key follows the identity the runtime resolves on every path a command may be sent
    through (in process and over the wire), not the spelling of the command: normalized page and reticle
    names, a page by name or by id, a reticle by name or by generated runtime id. Where the coalescer
    cannot prove that two spellings differ, it keeps their order; set-level commands and template
    identity (name or id) follow the same rule as reticles. (R4C-01, R4F-02, R4F-04)
  - Model every client configuration the publisher can send through, not only the one the tests
    build: in process, a `CommandClient` with transport map, and one without (`LatestBatchPublisher(config)`
    and the generated UDP transport), which resolves a page by its generated id alone, never checks the
    page name and derives named runtime ids from the page name as spelled. Read what each configuration
    really sends and checks before taking a difference of spelling as proof of two targets. A value a
    client derives from data the publisher does not have (the page name of the map for a page given by
    id only) is compared under every candidate the waiting frames give, within a linear budget, and
    what stays undecidable is stated in the handbook and pinned in a test comment. A budget's fallback
    is conservative and its consequence (no folding, growth to the cap) is documented; size the budget
    on realistic layouts with a growth test, and measure its worst case under the lock in Release.
    (R5-P1-1, R5-V-A, R5-V-B)
  - A shortcut that skips the identity analysis states its proof per runtime path, for the addressing
    shapes it accepts. "Two different keys differ on a facet both carry" is no proof: two names with one
    runtime id are one reticle over the wire, one name with two runtime ids is one reticle in process,
    two page names with one page id are one page without transport map. Test each rejected shape with a
    lifecycle (upsert, removal, recreation) through every path: in process, and through the real
    `CommandClient` with and without transport map, Protobuf serialization and a runtime. A path-aware
    random property test over these shapes must fail on the code before the fix. (R5-F04, R5-P1-1)
  - A rule the client reads back from the runtime (an alias spelling, a derived id) comes from one shared
    helper, or a test builds it with the runtime's own function. (R5-P2-3)
  - Every fold rule cites how the runtime resolves the target and is keyed the same way: normalized or
    exact name (reticle and page names are normalized, container names are exact), a page used or
    ignored (a static reticle by generated id ignores its page), a name against a generated id. A fold
    keyed differently from the runtime is unsafe or useless. Each command kind is covered, not only
    reticles: strobes, page views and updates that address no target need the same growth test.
    (R4V4-03)
  - Every part a split delivers is a state the client could see: check what each intermediate part shows
    (a recreation separated from its removal must not display a "ghost"), not only the end state. (R4C-02)
  - The property generator mixes addressing forms, letter case, set-level commands, id-only templates and
    bulks above the split size; a generator that cannot produce the case cannot see the defect. (R4C-03,
    R4F-04)
  - "Keep the order when identity is unprovable" must stay bounded: test the mixes that trigger it with
    thousands of frames during an outage, and bound the delivered command count and the cost of one
    submission (entries scanned or allocations). The bound is a hard cap with a refusal, never a fold
    that is exact only below some count: a fold past a bound broke the order it was meant to keep
    (R4V3-01, R4V3-02, R4V4-01). (R4F-02)
  - Work done under the publisher lock grows near-linearly with the keys of the unsent batch, including
    the keys that share one name, one runtime id or one page: no loop over pairs. A faster grouping is
    proven exact against the former one, kept as a reference in the tests, on random and adversarial keys,
    and its growth is asserted with deterministic operation counters on those layouts. (R5-F05)
  - A correctness fix that adds work to the common case looks for an exact cheap proof first (one shape,
    hashes compared in place) that falls back to the full analysis on any doubt: a shared value, a hash
    collision, a probe limit. Test the fallback with forced collisions, count that the common case builds
    no string and calls no grouping, and measure the whole submission before and after with the
    benchmark the documentation cites. (R5-P2-1)
  - A fold rule added to fix a bound is verified against the runtime's whole-batch refusal: one refused
    command rolls back every command of the merged batch, unrelated reticles and removals included. Apply
    the coalesced batches to a real runtime in the test (an end-state oracle), with a send that succeeds,
    and check that no fold moves an upsert past a removal of another addressing, or moves an id map into
    an entry whose template carries no generated id. A test whose sends all fail checks sizes only.
    (R4V4-01, R4V4-02, R4V4-06)
  - The end-state oracle compares the whole runtime state, not one component: static reticles, every
    strobe (each selected in turn), containers (each page activated), page views and the window, against
    a fresh replay of the accepted frames, through the real threaded publisher. An oracle that compares
    dynamic reticles only cannot see a fold of another command kind. (R4V4-06)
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
- **A cap on a queue refuses merges, never a lone item, and never loses committed content.** Check, for
  each command kind, N accepted and N + 1 refused; that a refusal leaves the queue identical and wakes a
  blocked retry once; and that an item submitted when nothing is queued is accepted whatever its size
  (a refusal there can never be retried successfully). Then follow every refusal path back to the
  caller: when the caller has already committed its "last sent" state (a builder callback that clears
  dirty flags), a refusal after that commit loses the content for good. Refuse before the commit, or
  keep the built content. Prove "no loss" through the public client path (generated API), not only
  through the raw overload. (R4V5-01)
  - Prove it through the client's documented loop (`ui.Run()`, stage, submit), not only with
    back-to-back submissions: a per-cycle reset such as `ClearDirty()` drops what a refusal left
    staged. Cover every handle kind the loop resets (static reticle, strobe, widget, dynamic delta).
    (R4V6-01)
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
- **A tree walk that feeds a write reports every part of the tree it did not read.** Grep
  `skip_permission_denied` and every `directory_options`: a skipped folder is a silent truncation. Check
  what `increment(ec)` does on error (with libstdc++ the iterator becomes the end: the rest of the tree is
  dropped), and that a failure in one folder neither ends the walk nor goes unreported. Decide explicitly
  what a link to a folder, a Windows junction and a dangling link do, and write it in the handbook. Test
  with a folder link, a link loop, a dangling `*.json` link and an unreadable folder; when the test may run
  as root, where `chmod 000` restricts nothing, inject the failure through a folder-reader seam and keep
  one run as an unprivileged user (`setpriv --reuid=65534`). (ST-01, ST-02, ST-13)
- **A write that renames a staged file over its target checks the target with `symlink_status()` first.**
  `rename()` replaces a symbolic link with the staged file: the link becomes a regular copy, the file it led
  to keeps the old content, and a rollback that renames the backup back does the same. `is_regular_file()`
  and `exists()` follow the link and see nothing wrong. Test every write, deletion and rollback path with a
  link to a file inside and outside the root, a dangling link, a link and its target in one transaction and
  a folder turned into a link after the review, and compare `read_symlink` and the bytes after each refusal.
  The review that shows the plan applies the same check as the writer, or the user confirms and then fails.
  (R4-F03)
- **A reference matched by path is also matched by file.** Two lexically different paths can lead to one
  file (a link, a hard link): a rename that finds its referrers with `PathsEqual` misses the ones that go
  through the other path. Compare with `std::filesystem::equivalent()` before deciding that a reference is
  unrelated. (R4-F03)
- **A per-file refusal in a writer is checked against what each caller writes.** Save serializes every
  file of the window, edited or not: a refusal on one file blocked every Save until unchanged files left
  the transaction. Compare the bytes first (size, then blocks), and let a skipped file still publish its
  revision, read from the file as it is. Test a Save that edits another file while the refused one is
  unchanged, and one that edits it. Grep the callers for paths resolved before the writer
  (`weakly_canonical`, `canonical`, `relative`): a check made on the named path never sees a link that was
  already resolved. (R4C-04)
- **Checks are ordered so that the refusal names the real cause.** `exists()` follows a link, so an
  existence test placed before the link check answered "already exists" for a link. A check made before
  staging leaves a window until the promotion: say so where the behaviour is documented. (R4C-05)
- **A path is never folded lexically before the system resolves it.** `lexically_normal()` folds `link/..`
  into the folder that holds the link, which is not where the system goes: a write or a link check on the
  folded path lands on, or examines, another file. Keep `..` in the paths handed to a writer and its checks,
  key revisions by the resolved folder, and test with a folder link followed by `..` and a different file at
  the folded path; byte-compare every file of the tree and its links after the operation. (R4F-01)
- **Every entry point of a writer applies the same checks**: a global rename, Save, **Recover**, and
  definitions that no page names any more. Where a loader resolved a path (`weakly_canonical`), it keeps the
  named path wherever a link lies on it, or the writer never sees the link. Each entry point has its own
  test: a mutant that passes an empty root at one of them must turn a test red. (R4F-05, R4V3-04)
- **A spelling kept for the writer is not the base of what is serialized.** Relative paths inside a file
  are written against the folder of the file that was read, as the loader read them; test an unchanged
  item that holds a relative path and is reached through a link. (R4V3-03)
- **A prefix test normalizes the root once, where it enters, and accepts every spelling of it**: the
  lexical root, else the first part of the path that resolves to the resolved root. Test the root and the
  file spelled with `.`, with `..`, through a link above the root and in resolved form; a check that
  returns "not under the root" for a spelling skips itself in silence. (R4V3-05)
- **Path rules that differ by platform are stated per platform, and their tests detect the behaviour.**
  POSIX follows a link before `..`; Windows folds `..` first. A test that depends on it checks at run
  time (`equivalent` on the two candidate files) and skips with the reason, instead of failing or
  passing by accident on the other platform. (R4V3-06)
- **A walk over leading parts of a path starts from `root_path()`, never from the first element.** On
  Windows the first element of `C:\a\b` is `C:`, which resolves against the current folder of that drive.
  Build prefixes from `root_path()` and `relative_path()`, and test the helper on Linux with lexical
  inputs: no candidate equals the root path or a root name alone. (R4V4-07)
- **A refusal quotes the cause the scan recorded, not one inferred from where it was recorded.** A
  scan error on a dangling link read as "this file mentions the page" sent the user looking for a
  mention that does not exist. (ST-13)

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
- **After a rebase that merges several fixes, run the complete test binaries of every file the merged
  fixes touch**, not only those of your own change: a test of another fix was left red by a rebase.
  (R4-F01, R4F-03)
- **A test that counts attempts or inspects "the last attempt" states the batching rule it relies on.**
  Derive the expected counts from the production constants (`kMaxAtomicCommandWorkUnits`), and compare
  the concatenated delivered content with the submitted content, not one attempt with the whole queue.
  A split or a merge change then shows up as a precise difference and not as "12 vs 5". (R4F-03)
- **Retries and drains are bounded differently.** "At most one attempt per event" holds for failed
  sends; a successful partial send legitimately continues until the queue is empty, bounded by its size.
  Tests and runaway guards allow the drain and still catch a loop. (R4F-03)
- **A comparison by blocks is tested with a difference after its first block**, and a claim about
  allocations is measured on the inputs that change it (names of 16 characters or more defeat the short
  string buffer). (R4F-06)
- **A test whose transport or resource always fails counts attempts and stops a runaway loop**, and
  every `while` that waits for a state has an iteration bound. A busy-loop or never-reached-state
  mutation must turn the test red, not hang the suite. (R4-F02, R4-F04)
- **A helper that needs a class's private state is a member or a named friend, never a duck-typed
  `template<typename ImplType>`.** Grep both spellings, `template <typename` and `template<typename`,
  on the diff. (R4V6-03)
- **A test driver that waits on `Flush()` from a helper thread keeps one waiter at a time.** Joining
  a second waiter while the worker is held in a send blocks until the send's guard expires: the send
  then fails on its own, the test turns slow and its interleaving changes silently. (R4V4-06)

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
- **A documented count says what it counts, in the unit of the constant.** "16 changes" against a
  constant of 16 segments was off by one. Derive the documented figure from the code and test it at the
  boundary. (R4V3-02)
- **A claim of exactness lists what it does not cover, and a rationale is checked against every
  input.** "The end state equals one-by-one execution" must name the orders that are not kept (the
  creation and draw order of dynamic reticles, a strobe magnet); "everything fits" must hold for every
  kind a client can send, dynamic instances included. When a change adds a refusal, re-read every
  "accepted"/"only after" contract and every "submit it again" advice it touches. A bound on kept
  or merged items counts every producer that can race (concurrent builders), and "accepted once X
  is delivered" holds only if nothing else can be queued meanwhile. (R4V5-02, R4V6-02)
- **A verification's findings all get a row here and a check, in the same change.** The proposals of
  a fix report are applied, or rejected with a reason; a risk recorded without a fix is listed as
  open. (R4V4-04, R4V5-03)
- **Every public header added by a change carries `@file`, and every function `@param` and
  `@return`.** (TD-12)

## HUD symbology

- **Two paths to one picture are compared with each other.** When a symbol is placed by one formula
  and its neighbors by another, a test projects the same physical point through both. A test that
  re-applies the formula of the code pins its sign, right or wrong. (HUD-01)
- **A shortened label keeps the digits that identify the value.** Check it on both sides of a wrap and
  above one hundred. (HUD-02)
- **A caption names the quantity actually shown.** Trace the value from the contract to the text:
  unit, reference and source. (HUD-03)
- **A display field without data is blank.** Search the formatting layer for literal example values.
  (HUD-04)
- **A clamp is not applied to a symbol whose position is an angle, unless the symbol says so.** Hide
  it or add the limit-X. (HUD-05)
- **Fields are added at the end of public structs.** An insertion compiles and shifts every positional
  initializer. (HUD-06)
- **A bound is applied after rounding, or on the rounded grid.** (HUD-07)
- **One page has one angular scale and one origin.** Express a mil-sized reticle and the pitch ladder
  in the same unit and compare them; project the zero angle and look for the cross. (HUD-12)
- **A size taken from a manual is authored in its own unit and tested in it.** Read the authored value
  back in milliradians; a page-unit number hides a radius taken for a diameter. (HUD-14)
- **When an origin or a scale moves, re-check every window, limit and clamp that assumed the old one.**
  Sweep roll and pitch, and require that at least one horizon crosses the visible window. (HUD-13)
- **A caption checks the mode it belongs to.** Read what it shows when a sub-mode is left over from
  another master mode, and when two presentations are active. (HUD-09)
- **A float is bounded before it is cast to an integer**, NaN included: `max(NaN, 0)` is NaN. (HUD-10)
- **A test input makes the expected value differ from the untouched one.** An expected position of
  zero also passes when nothing sets it. (HUD-11)
- **A real-time loop that catches up has a limit.** Check what happens after the process was
  suspended. (HUD-08)

## Finding identifiers

Prefixes: `RS` runtime and stream, `ED` editor, `AP` API LEVEL 1 pipeline, `TD` tests and documentation
(first review pass); `V2R` and `V2E` are the second pass, on the corrections of the first; `ST` is the
adversarial stress pass that followed. `R4-` marks the round-4 findings of the maintainer on pull
requests #159 and #161; `R4A-`, `R4B-`, `R4C-`, `R4D-`, `R4E-` and `R4F-` mark the findings of the
independent reviews of the round-4 corrections, one letter per review report; `R4V-` marks the
findings of the verification of the round-4 fixes, and `R4V2-` those of the second verification, of
the fixes of the `R4V-` findings; `R4V3-` marks the findings of the verification of the #161 round-4
fixes (its `N3` to `N6` are `R4V3-03` to `R4V3-06`); `R4V4-` marks the findings of the final
verification of #161 (its `V2-01` to `V2-07` are `R4V4-01` to `R4V4-07`); `R4V5-` marks the
findings of the verification of the unsent-batch cap (its `N3-1` to `N3-3` are `R4V5-01` to
`R4V5-03`), and `R4V6-` those of its re-verification (its `N4-1` to `N4-3` are `R4V6-01` to
`R4V6-03`). `R5-` marks the round-5 findings of the maintainer on pull request #161, under their own
numbers, `R5-P` those of the two reviews of their fix, and `R5-V-` those of its verification.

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
| ST-01 | An unreadable folder was skipped in silence by the asset scan: both global renames ran on a partial tree and left a window naming the old page |
| ST-02 | A window reached only through a link to a folder was neither scanned nor reported, so a rename on disk was partial |
| ST-13 | A dangling `*.json` link blocked every page rename with a refusal that did not say it was a dangling link |
| R4-F01 | The publisher reduced a pending removal followed by an upsert of the same dynamic reticle to the upsert: the removed instance was patched instead of recreated, or refused for another template |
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
| R4-F03 | A global rename wrote through a `*.json` link: the link became a regular copy, the file it led to kept the old name, and a rollback did not restore the link |
| R4C-01 | The publisher's lifecycle key split one reticle addressed two ways (page name or id, letter case, name or runtime id), and the removal barrier was lost |
| R4C-02 | The 512-unit split could separate the existence-only upsert from its removal: a removed reticle was displayed for a send interval or more |
| R4C-03 | The sequential-versus-coalesced property test could not generate R4C-01 or R4C-02 |
| R4C-04 | After R4-F03, one unchanged linked template blocked every Save, while widget definitions were written at the file their link led to |
| R4C-05 | A link at the place of a new file was refused as "already exists"; the check-then-rename window was documented only in Doxygen |
| R4F-01 | Save wrote a widget definition into another file: `pages/../widgets/x.json` was folded lexically while `pages` was a folder link, on every Save of such a window |
| R4F-02 | One reticle addressed by runtime id on a page addressed by name made the coalescer carry every command: an unbounded queue and a submission cost growing with it |
| R4F-03 | Three publisher tests of #159 were left red after the rebase on the 512-unit split |
| R4F-04 | Set-level commands and template identity did not follow the identity rule of R4C-01; the handbook over-claimed sequential equivalence |
| R4F-05 | A widget definition that no page named any more was written through a link |
| R4F-06 | R4C-01 to R4C-03 had no check or row here, an allocation claim held for short names only, and the block comparison of R4C-04 was tested on one block |
| R4V3-01 | Primitive name/id writes on one dynamic reticle were kept as one ordered entry per conflicting upsert: an unbounded queue during an outage, while the documentation claimed a bound whatever the mix |
| R4V3-02 | Beyond the ordered-segment bound, a removal through an addressing that already held one was dropped: a reticle the client removed stayed displayed; the documented limit was off by one |
| R4V3-03 | After R4F-05, an unchanged widget definition reached through a file link, with a relative image, blocked every Save: its image path was serialized against the link folder |
| R4V3-04 | The folder check of Recover had no test: a mutant passing no root survived |
| R4V3-05 | An asset root or a file spelled with `.` (or through a link above the root) made the folder check skip itself |
| R4V3-06 | Tests assumed that `..` follows links (POSIX only; Windows folds `..` first), and three publisher tests rely on a 5 s hold that a slow Debug build may exceed |
| R4V4-01 | Beyond the bound of unprovable addressings, a folded upsert moved past a removal of another addressing: the runtime refused the whole merged batch, and unrelated reticles and removals were lost |
| R4V4-02 | A fold moved the generated-id maps into an earlier entry whose template carried no generated id: the in-process runtime refused the whole batch |
| R4V4-03 | Strobe, page view and unaddressed static or container updates grew by one pending entry per frame, while the documentation claimed a bound whatever the number of frames |
| R4V4-04 | The handbook's remaining limits and this checklist missed findings (R4V3-01, R4V3-02, the R4-F01d proposals), and a timing risk was recorded without a fix |
| R4V4-05 | A fuzz generator drew several random values inside one call's arguments: the fixed seed gave different frames per compiler |
| R4V4-06 | The new fuzz test made every send fail and never applied a batch to a runtime, so R4V4-01 and R4V4-02 passed it |
| R4V4-07 | The resolved-root fallback started its prefixes at `C:` on Windows, which resolves to the current folder of the drive: Save could check folders above the asset root (by reading, unverified on Windows) |
| R4V5-01 | The unsent-batch cap refused a frame above it even when nothing was unsent; through `SubmitLatest(BatchBuilder)` and the generated API, the builder had already committed the client's last-sent state, so the content was lost for good |
| R4V5-02 | The new documentation over-claimed: exactness ignored the creation and draw order of dynamic reticles, the cap rationale claimed every target fits, the `BatchBuilder` contract and "submit it again" advice ignored the refusals |
| R4V5-03 | This checklist lacked the cap and refusal rules, rows R4V3-01 and R4V3-02, checks for R4V4-03 and R4V4-04, and the fix report's proposals |
| R4V6-01 | Under the documented `ui.Run()` loop, a change staged in a generated frame refused before building was dropped by `Run()`'s `ClearDirty()`: static, strobe, widget values and dynamic deltas never reached the runtime |
| R4V6-02 | Two statements of the kept-frame contract were inexact: "at most one" kept builder frame (racing builders merge into it) and "accepted once the waiting frame is delivered" (a kept frame or another submission can be unsent then) |
| R4V6-03 | Four helpers reached the publisher's private state through duck-typed `template<typename ImplType>` functions, which the AGENTS grep (with a space) missed |
| R5-F04 | The publisher took two different dynamic reticle keys of one addressing shape as two reticles: two names with one runtime id (one reticle over the wire) or one name with two runtime ids (one reticle in process) lost the removal barrier between them |
| R5-F05 | The identity grouping of dynamic reticle keys compared every pair of keys sharing a name or runtime id, and every unknown wire identity with every runtime id, under the publisher lock: quadratic in the keys of one identity |
| R5-P1-1 | The F04 fix and its grouping took two page names as two pages; the publisher's own client without transport map resolves the page by id alone, so a removal through another page name on the same page id lost its barrier |
| R5-P2-1 | The F04 fix analysed every named or generated batch with strings and sorts: about 30 % more per submission, where an exact cheap proof exists |
| R5-P2-2 | The property tests could not draw the F04 shapes, and the wire tests used a client with transport map only |
| R5-P2-3 | The runtime id alias spelling was duplicated in the client without a test against the runtime's own |
| R5-P2-4 | A hash constant truncated on Win32, and a handbook sentence and cost figure that did not match the code |
| R5-V-B | The budget of the R5-V-A comparisons (4n + 64) was below plausible layouts (10 pages by name, 50 names by page id): past it nothing folded and the waiting frame grew to the cap; the fallback was undocumented |
| R5-V-A | Through a mapped client, a name on a page given by id only (no page name in the waiting frames) was never compared with names on a page given by name only: two colliding names lost the removal barrier, or the merged batch was refused |
| HUD-01 | In a right bank the horizon, pitch ladder, bank scale and landing pitch line tilted left while the flight path marker was right; a test pinned the wrong sign |
| HUD-02 | The heading labels dropped the hundreds digit: 350 read `50`, 010 read `10` |
| HUD-03 | The speed box read `C` over a true airspeed, the altitude box read `R` over a barometric altitude, and one range field mixed nautical miles and thousands of feet |
| HUD-04 | Navigation mode showed a frozen distance, a frozen time and a fixed steerpoint diamond |
| HUD-05 | The -2.5 degree landing line was clamped to the glass and could appear above the horizon |
| HUD-06 | A new field in the middle of `AircraftState` shifted every positional initializer after it |
| HUD-07 | An altitude clamped to 99,999 then rounded to ten feet read `100,000` |
| HUD-08 | The scene publisher replayed every missed tick after a pause: 259 packets in 200 ms after five seconds |
| HUD-09 | The mode line read `ILS` over an active CCIP, and `CCIP` in navigation mode with a leftover weapon mode |
| HUD-10 | A missile time of NaN or 1e30 was cast to `int`: undefined behaviour, displayed as `T-2147483648` |
| HUD-11 | Nineteen of twenty mutants of the first version passed its tests; the Rmax2 mark was checked at the value zero |
| HUD-12 | Seen by the maintainer: angles were drawn over 30 degrees around the page center while the mil-sized reticles used 20.5 degrees and the boresight cross stood at the top |
| HUD-13 | After the origin moved to the boresight cross, neither horizon was drawn in a banked climb: the limit ignored the side of the window |
| HUD-14 | The flight path marker was 12.9 mR across instead of 10, with 36 mR pitch bars instead of 25 and a 48 mR bank scale instead of 70 |
| LH-01 | The LHLD compass rotation used the opposite sign of the steerpoint projection, so north was mirrored for every heading except 0 and 180 degrees |
| LH-02 | The client generator copied a line feed of an authored text into a C++ string literal, which produced a source file that does not compile |
| LH-03 | A datalink symbol next to a radar track took the capture of the acquisition strobe, so BUG failed intermittently |
| LH-04 | The LHLD application never read its overlay controls back, so an input source that ignores them left the page and its buttons in different modes |
| LH-05 | Entering air combat from the 4:1 expanded FCR designated a track outside the expanded area and showed an empty scope |
| LH-06 | The HSD route and ground-map freeze options changed their legend only |
| LH-07 | Ground returns jumped by 10 NM each time the 600 s demo clock wrapped |
