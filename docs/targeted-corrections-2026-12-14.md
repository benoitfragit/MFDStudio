# Targeted corrections — 14 December 2026

## Scope and starting evidence

Pull request #159, branch `fix/open-issues-batches`, audited HEAD
`acd11961671101770338223fba06c462f9e9cdb1` (both Windows CI jobs green on that
commit). Root `AGENTS.md` was read. Both reported findings were confirmed in
their named paths before any modification. One adjacent defect was found while
checking the watcher's lifecycle invariants and is listed with F02.

## Superseded by a7250df and the review pass

This record was written for commit `a6df11a`. Two later changes modified the
watcher policy it describes; the rows below are amended to match the code and
marked *(amended)*.

- Commit `a7250df` anchors the baselines of authored JSON (window, pages, reticle
  templates, widget definitions) to the revisions captured from the bytes the
  loader parsed or the commit staged, instead of letting the worker retake them.
  A failed Save or a failed global rename keeps the previous revisions and does
  **not** re-arm the watcher. A partial write (global rename) keeps the revisions
  of the files it did not touch.
- The review pass of PR #159 extracted that bookkeeping into
  `internal::MergeWatchedAssetRevisions` (replace on load, merge on write, drop
  files no longer watched) with unit tests, and fixed a repeated prompt: once an
  external change is collected the editor drops the revisions it held
  (`ForgetAssetRevisionsAfterReportedChange`), so **Keep editing** followed by a
  global rename no longer reports the same edit twice. A successful global rename
  now also clears the Undo history (`EditorApplication::FinishGlobalRename`).
- The second review pass of PR #159 closed what that pass left open or opened:
  `FinishGlobalRename` also rewrites or removes the crash-recovery snapshot, and
  a successful load removes it (`EditorRecoverySnapshotPolicy.h`); the plan kept
  by a review popup is computed again on **Rescan** and when the editor window
  regains focus, and a confirmation executes only the plan that was displayed
  (`EditorPlanReview.h`), for the page import review as well; shortcuts that
  change the document or the files are ignored while a popup is open
  (`EditorShortcutGate.h`); page import and usage highlight report a scan cut
  short (`internal::FindStoppedScanError`).

## Finding-to-correction matrix

| Finding | Confirmed cause and correction | Regression coverage |
| --- | --- | --- |
| F02 (P2) | `EditorAssetWatcher::DetectExternalChange` ran `ReadState` → `FingerprintContent` for every watched file up to 4 MiB on the editor thread at each poll, and `Watch` did the same on every load/save. The 4 MiB bound was a size check before opening; the read loop itself was unbounded. Surveillance now lives in `internal::AssetFileSurveillance`, a thread-free state machine run in bounded cycles (512 metadata reads, 8 MiB hashed, one whole file always allowed) by one persistent worker owned by `EditorAssetWatcher`. The editor thread only swaps a file list or reads a flag under a mutex that is never held across I/O. Results carry a generation number and are dropped when the file set changed meanwhile. The fingerprint bound is enforced in the read loop. *Superseded by R4-F05 (PR #159, round 4): a cycle now makes up to 2,048 metadata reads and 64 verification reads paid from a 512 KiB-per-cycle byte credit that only verification spends; new baselines have their own 4 MiB allowance per cycle; "one whole file always allowed" is gone. See the editor handbook, "External change detection".* | `EditorAssetWatcherTests.cpp`: the 12 existing tests keep their assertions and now run through the worker; 13 scripted-filesystem cycle tests (unchanged files, same timestamp and size, deletion/reappearance, unreadable files, growth past the limit, 1,000-file budget, starvation, zero budget, interruption) and 8 worker tests (no filesystem call on the owner thread, coalesced polls, stale result rejection, rearm during baseline, rearm after an uncollected change, clear, shutdown idle and mid-read). |
| F02-b (P2, found during this work) | Global page and reticle renames rewrite, move and delete watched files through `CommitAssetFiles` without re-arming the watcher, so the editor's own rename was reported as an external change at the next poll, and a failed save could do the same after its rollback. *(amended)* `ExecutePageRenamePlan` and `ExecuteReticleRenamePlan` re-arm the watcher through `FinishGlobalRename` with the revisions of the files they committed, and only when `Execute` succeeded. A failed rename and the failure branch of `SaveAll` keep the previous revisions and do not re-arm: a failed transaction cannot establish a trusted baseline. | *(amended)* No unit harness exists for `EditorApplication`. The rearm semantics are covered by `ChangeNotCollectedBeforeAnEditorSaveIsDiscardedByTheRearm` and `RearmingWhileTheBaselineIsPendingAdoptsOnlyTheLatestFileSet`; the revision bookkeeping by `WatchedAssetRevisionsTests.*` (5 tests) and `WorkerReportsAKeptChangeOnceWhenRevisionsAreForgottenBeforeAPartialRearm` (which drives the helpers itself, in the editor's order); the editor's own write by `SuccessfulWriteRevisionDoesNotReportTheEditorsOwnWrite`. The rename call sites still need the manual check below. |
| R03 (P1) | `CheckGl` called `glGetError` once before and once after CPU fallback texture creation and each upload. Any flag left by earlier, unrelated OpenGL calls on the shared context made the "before" check throw; `EnableCpu`/`Update` then turned it into a terminal `Fail`. A single read after the operation also left further flags pending for the next upload. `GlErrorBoundary` now drains pending flags (bounded to 16 reads) when the operation starts and records them as foreign in the status diagnostic; only flags raised inside the boundary fail the stream. `GL_CONTEXT_LOST` or a queue that does not drain throws `GlContextUnusable`, reported as a fatal error rather than `Unsupported`. State restoration now happens inside the boundary. Budget, retry, D3D11/WGL ownership and fence logic are untouched. | `GlErrorBoundaryTests.cpp`, injected errors, no GPU: foreign error then valid operation, several pending errors, genuine initialization failure, genuine upload failure after foreign errors, accumulation across uploads, persistent error before/after with exactly 16 reads, context loss before/during, clean-context cost of one read per side, diagnostic note. `GpuIntegration.cpp`, real hardware only: `gl-foreign-error` runs the complete existing CPU scenario (pixels, pixel-store restoration, budget refusal with displayed frame preserved, budget recovery, reconfiguration) with real `GL_INVALID_ENUM`/`GL_INVALID_VALUE` raised before every update; `gl-init-error`, `gl-upload-error`, `gl-context-lost` inject one error into the stream's own operation on the real pipeline. |

## Watcher lifecycle and concurrency invariants

> Superseded in part by the round-4 change R4-F05: the per-cycle budgets are now separate for
> metadata checks and content fingerprints, verification reads are paid from a byte credit that
> baselines do not spend (they have their own allowance), and a load or save no longer re-reads files
> whose revision is already known. R4E-01 then made every re-arm keep the reference the worker holds
> for a file still watched without a revision. See `docs/src/handbook/editor.md`.

| Event | What happens | Why no stale or false notification |
| --- | --- | --- |
| Open, reload, recovery, import *(amended)* | `LoadWindowConfiguration` → `RearmAssetWatcher(revisions, true)` → `Watch` | New generation; older results are dropped at publication. The revisions captured by the loader replace the known ones and are the baselines of the authored JSON: their metadata is compared from the first cycle, their content when the verification sweep reaches them, within the bound of the editor handbook (amended by R4-F05). Only files without a revision (images) take their baseline on the worker. *Superseded by R4E-01 (PR #159, round 4): a load or reload keeps the worker's reference for every path still watched without a revision; only a path watched for the first time takes its baseline on the worker.* |
| Save, global rename, success *(amended)* | Writes complete on the editor thread, then `RearmAssetWatcher(revisions, false)` → `Watch` | The committed revisions are merged into the known ones; files the operation did not write keep theirs. A cycle that observed the files mid-write belongs to the previous generation. A change published but not collected is cleared by `Watch` and, for a file the operation did not write, detected again from its kept revision when the editor still holds one. It holds none for files that never get one (images), nor for any JSON after a reported change (see "External change collected" and the remaining risks): such a file takes its baseline from the disk at the re-arm. *Superseded by R4E-01 (PR #159, round 4): such a file keeps the reference the worker already holds, and a change the worker adopted but the editor never collected (not collected yet, or seen by a cycle the re-arm discarded) is reported again after the re-arm.* |
| Save, global rename, failure *(amended)* | No re-arm; the known revisions are kept | A failed transaction cannot establish a trusted baseline. The worker keeps comparing the disk with the revisions of the last load or successful write. |
| External change collected *(amended)* | Prompt raised; the editor drops the revisions it held | The reported file was re-baselined by the worker when it was detected. The dropped revisions cannot be handed back by a later partial re-arm, so one edit is reported once. |
| Reload prompt answered *(amended)* | Reload re-arms with the loader's revisions; Keep editing does nothing more | After Keep editing, the files written later get their committed revisions; the others take their baseline on the worker at the next re-arm. *Superseded by R4E-01: the others keep the worker's reference, which is the reported state.* |
| Prompt pending | No poll, so no cycle is scheduled | A change published meanwhile stays latched for the next poll. |
| Poll while a cycle is pending or running | Not scheduled again | At most one cycle per poll, never two at once. |
| Rearm during a cycle | Interruption flag set under the mailbox mutex | The cycle returns before its next file; its result fails the generation check. |
| Shutdown | Destructor sets the stop and interruption flags, then joins | The worker finishes at most the file it is reading. It never touches editor objects. |
| File modified while being read | Hash of a torn read differs from the baseline | Reported as a change, like before; metadata is re-read after a content mismatch so one edit is not reported twice. |

There is no project-close or Save As path in the editor at this HEAD.

## Text atlas mipmaps and external stream errors

`TextLayoutCache::SelectRasterFont` and `GlyphStrokeRenderer` create atlas copies
and call `GenTextureMipmaps`, `SetTextureFilter` and `rlTextureParameters` lazily
while drawing, on the same context and thread as the stream receiver, between
two `StreamReceiver::Update` calls. Nothing in the repository reads the OpenGL
error queue after these calls (the only `glGetError` was the stream's). Any error
they raise on a given driver therefore stayed latched until the next CPU fallback
upload and, before this correction, permanently failed the stream. With the
boundary such an error is drained and reported as unrelated. The stream's own
texture has one level and `GL_LINEAR` filtering and is unaffected by the atlas
parameters; `UploadState` still saves and restores the texture binding that
`GenTextureMipmaps` leaves at zero. raylib's own implementation of these calls
was not re-audited.

## Local validation

Linux x86_64, GCC 13.3 and Clang 18, C++17. The product cannot be configured
here (no network for FetchContent, no X11, no Windows SDK), so this is **not** a
product build and GoogleTest itself was unavailable. The real sources below were
compiled with a minimal local stand-in for the GoogleTest macros and run:

- `EditorAssetSurveillance.cpp`, `EditorAssetWatcher.cpp`,
  `EditorAssetWatcherTests.cpp`: 33 tests pass; clean under
  `-fsanitize=address,undefined` and under `-fsanitize=thread`; 300 further runs
  in four parallel processes on two cores without a failure. *(amended)* That
  count is the one of `a6df11a`. The file holds 37 enabled tests at `a7250df` and
  44 after the review pass, run in the real `mfd_editor_tests` binary (GoogleTest,
  GCC 13, Linux) during that pass.
- `StreamGlErrors.cpp`, `StreamBudget.cpp`, `StreamProtocol.cpp` with
  `GlErrorBoundaryTests.cpp`, `BudgetTests.cpp` and `ProtocolTests.cpp`: 20 tests
  pass (12 new, 8 existing) under `-fsanitize=address,undefined`.
- Warnings: `-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshadow
  -Wold-style-cast -Wnon-virtual-dtor` clean on the new sources with both compilers.
- The Windows-only translation units (`StreamGl.cpp`, `StreamReadback.cpp`,
  `StreamGeneration.cpp`, `StreamReceiver.cpp`, `GpuIntegration.cpp`, with and
  without `MFD_STREAM_TEST_HOOKS`) were syntax-checked against stand-in SDK
  headers only. `EditorApplication.cpp` and `EditorApplicationWorkflow.cpp` were
  not compiled locally. The Windows CI build is their first real compilation.

## Watcher measurement

GCC 13.3 `-O2`, two cores, warm page cache, real files of 16 KiB, 20 polls per
size. "Legacy" is the former poll (stat, read and hash every file on the calling
thread), reproduced in the benchmark. Reproduce with
`mfd_editor_tests --gtest_also_run_disabled_tests --gtest_filter=*AssetWatcherBenchmark*`.

| Files | Legacy poll, editor thread (mean / worst) | New poll, editor thread (mean / worst) | `Watch()`, editor thread | Background cycle (mean / worst) | Background baseline |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 100 | 2.97 ms / 3.26 ms | 0.012 ms / 0.031 ms | 0.13 ms | 2.93 ms / 3.79 ms | 3.9 ms |
| 500 | 14.28 ms / 16.01 ms | 0.012 ms / 0.017 ms | 0.73 ms | 14.26 ms / 16.56 ms | 14.5 ms |
| 1,000 | 30.98 ms / 38.59 ms | 0.014 ms / 0.041 ms | 1.78 ms | 15.25 ms / 17.11 ms | 30.9 ms |

The legacy cost was paid on the editor thread at every poll and again at every
load and save: two 60 Hz frames for 1,000 small files with a warm cache, and more
on a cold cache, a network share or under on-access scanning. The editor-thread
cost is now a mutex-protected flag exchange that does not depend on the collection
size. The background cycle stops growing at the budget (512 files here), which is
why 1,000 files cost the same per cycle as 500 and take two cycles to cover.
*Superseded by R4-F05 (PR #159, round 4): the budget is no longer 512 files per
cycle for both checks; see the F02 row above and the editor handbook for the
current budgets, their guaranteed latency and the measured cost.*
`Watch()` still normalizes and sorts paths on the editor thread, once per load or
save, without filesystem access. These figures are from a Linux sandbox, not from
Windows; they show the shape of the change, not Windows timings.

## Windows validation and remaining manual checks

The PR CI builds VS2022 Win32 Debug and Release and runs the `*-ci` test
presets, which exclude tests labelled `gpu` or `local`. The CI therefore compiles
`external_stream_gpu_test` with the new modes but does not run it. See the PR
checks for the result on the correction commit.

Not executed anywhere for this correction, and required on a workstation with a
D3D11/WGL GPU:

```powershell
cmake --preset vs2022-win32
cmake --build --preset debug-win32
ctest --preset test-debug-win32 -L gpu --output-on-failure
```

This runs the seven existing stream GPU tests and the four new ones
(`ExternalStreamForeignGlErrors`, `ExternalStreamGlInitializationFailure`,
`ExternalStreamGlUploadFailure`, `ExternalStreamGlContextLoss`). The last three
inject the error through the test-only error reader: they prove the receiver's
reaction on the real pipeline, not that a driver produces that error. A real
context loss (driver reset) was not provoked.

Manual editor checks: rename a page and a reticle template globally and confirm
that no **Files changed** prompt follows; edit a watched JSON file in another
program and confirm the prompt appears once within about two seconds; open a
project on a slow or disconnected network share and confirm the editor stays
responsive. *(amended)* Also: after such an external edit choose **Keep editing**,
rename another page globally, and confirm that no second prompt follows; after a
global rename confirm that **Ctrl+Z** reports an empty history.

### Call sites no unit test reaches *(added by the second review pass)*

`EditorApplication` has no unit harness. The decisions below live in pure
helpers with unit tests; that the application calls them is checked by hand.
Each line names the call a revert of which no test would notice.

1. **History dropped after a rename** (`DiscardHistoryAfterGlobalRename` in
   `FinishGlobalRename`, called by `ExecutePageRenamePlan` and
   `ExecuteReticleRenamePlan`): rename a page, then a reticle template; after
   each, **Ctrl+Z** and **Ctrl+Y** report an empty history.
2. **Recovery snapshot after a rename** (`ApplyRecoverySnapshotAction` in
   `FinishGlobalRename`): in a project where two windows share one page, edit
   the open window, wait 30 seconds for the autosave (the file
   `.editor_recovery.json` appears in the `--asset-directory` folder, or in
   `examples/demo/assets` without that option; the project must lie below that
   folder to be recoverable), rename the shared page globally, kill the editor
   process at once, restart, choose **Recover**:
   both windows load and show the new name. Repeat with a clean document
   (**Discard and reload** before the rename): after the kill no **Recover
   session** prompt appears.
3. **Recovery snapshot after a load** (`ApplyRecoverySnapshotAction` in
   `LoadWindowConfiguration`): edit, wait for the autosave, choose **Discard
   and reload**, kill the editor, restart: no **Recover session** prompt. Then
   kill a session with a pending autosave, restart, and drop a window JSON on
   the editor while the prompt is shown: the prompt stays and **Recover** still
   restores the previous session.
4. **Revisions forgotten when a change is reported**
   (`ForgetAssetRevisionsAfterReportedChange` in `ReportExternalAssetChange`):
   the **Keep editing** check above.
5. **Review popups** (`ReviewedPageRenamePlan` / `ConfirmPageRename`,
   `ReviewedReticleRenamePlan` / `ConfirmReticleRename`,
   `ReviewedPageImportPlan` / `ConfirmPageImport`, `DrawRescanButton`,
   `RescanReviewsWhenFocusReturns`): open a rename review that is refused
   because of a broken JSON, fix the file in another program and return to the
   editor: the refusal is gone without retyping the name; break it again and
   click **Rescan**: the refusal is back. With an executable plan displayed,
   let a delayed script add a window that references the page while the editor
   window keeps the focus, then confirm: nothing is written, the popup lists
   the new window and shows *The assets changed since the review*; confirm
   again: the rename is applied. Same for **Import page** with a target file
   created by the script.
6. **Shortcuts under a popup** (`IsShortcutAllowed` in `HandleShortcuts`): with
   a rename review open and no text field active, press **Ctrl+Z**, **Ctrl+Y**,
   **Ctrl+V**, **Ctrl+X**, **Ctrl+S**, **Del** and the arrow keys: the document
   behind the popup, the status bar and the files do not change. Click the
   **New name** field: **Ctrl+Z**, **Ctrl+C**, **Ctrl+V** edit the field. Repeat
   the first part with a menu and with a combo list open.
7. **Truncated scan** (`ReticleUsageHighlightScanNotice` in
   `DrawReticleUsageHighlightPlaceholder`, and the import refusal shown by
   `DrawPageImportPopup`): start the editor with `--asset-directory` on a
   folder of more than 20,000 entries, select a library reticle with
   **Highlight usages** on: the panel says the list may be incomplete. Import a
   page with one reticle from such a folder: the review refuses and gives the
   scan budget as the reason.
8. **Glyph-stroke branch** (`FindGlyphStrokeFlag` in
   `DrawLibraryPrimitiveInspector`): a time primitive shows one **Thickness**
   control, a text primitive the glyph-stroke controls and the decorations, a
   line the generic **Thickness** field.
9. **Delete routing** (the `switch` on `ResolveLibraryDeleteTarget` in
   `DeleteSelection`): in Reticle Studio, **Del** on a selected primitive
   removes that primitive only; with the template selected it removes the
   template.
10. **Place in** (`ResolveWidgetInsertPlacement` in
    `DrawWidgetInsertTargetSelector` and `InsertWidgetDefinition`): on two Pages
    holding a container of the same id, select that container on the first
    Page, switch to the second: **Place in** reads **Page (root)** and a
    definition dragged onto the Page goes to the root.
11. **Authored text in rows** (`AuthoredRowScope`, `AuthoredTreeNode`,
    `AuthoredSelectable` in `DrawContainerTreeNode`; `DrawWidgetParentChoice`
    and the verbatim preview in `DrawWidgetInsertTargetSelector`): with
    containers `Left###Panel` and `Right###Panel` and one named `Zone##A`, each
    row of the sidebar tree and of **Place in** shows its whole text, is
    selected by its own click, and its context menu and row icons act on it.

## Remaining risks

- A filesystem call that never returns (dead network share) blocks the worker,
  so detection stops and closing the editor waits for that call. The editor
  thread itself is not blocked during the session.
- Detection latency is two polls instead of one; the poll period was halved to
  one second to keep the former two-second bound.
- For collections above one cycle budget, a same-timestamp, same-size content
  change is detected only when the round-robin reaches the file again.
- *(amended)* After a reported external change the editor holds no revision until
  it writes again. A global rename that follows re-baselines on the worker the
  JSON files it does not write, as for images: an external edit made in the one to
  two seconds before that rename is confirmed, and not collected yet, becomes the
  baseline without a prompt. Handing the revisions adopted by the worker back to
  the editor would close this window; it needs a change of the watcher interface.
  *Superseded by R4E-01 (PR #159, round 4): closed without that interface change.
  A re-arm keeps the worker's reference of every file the operation did not
  write, and the worker reports again a change it adopted but the editor never
  collected.*
- Draining consumes unrelated OpenGL error flags. They are reported in the stream
  diagnostic, but a component that later calls `glGetError` for its own purposes
  will no longer see them.
- `GL_OUT_OF_MEMORY` raised by other code before a stream operation is treated as
  unrelated, although OpenGL leaves the context state undefined after it.
