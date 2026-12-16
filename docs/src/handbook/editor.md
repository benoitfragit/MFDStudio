# Editor

`mfd_editor` is the visual authoring tool for windows, pages, and reticles. It
is optional: JSON files remain the source of truth, and you can author by hand,
in the editor, or mix both.

![Editor showcase](../images/editor/editor-showcase.png)

This overview uses one loaded workspace because it keeps the main authoring
surfaces visible at the same time:

- menu bar: global entry points for file, page, reticle, and help workflows
- navigation sidebar: page tree plus reticle library, with one shared filter
- layer inspector and helper panels: layer focus, minimap, and validation state
- page preview: the main authoring canvas for selection, zoom, and layout work
- right inspector: the editable properties of the current page, reticle, or primitive

The shell uses one Material-inspired dark design system throughout the executable
and the API LEVEL 1 extension: Segoe UI on Windows (with a readable fallback),
tonal elevation instead of stacked outlines, aligned label/value rows, turquoise
state accents and blue interaction accents. Rounded project chips, circular ghost
icon buttons, spacing and focus states are shared by the app bar, sidebars,
viewport tools and inspectors; extension code never creates a second visual theme.

## Start

```powershell
cmake --build --preset debug-win32 --target mfd_editor
```

The editor starts with a branded but intentionally empty resume hub. The
monochrome MFDStudio mark is drawn from compiled geometry and does not depend
on the optional `branding/` directory. Open a source window JSON or create a
new window from scratch: it never auto-loads staged `_Exec` copies, so you do
not accidentally edit runtime artifacts instead of the repository assets.

![Editor start page](../images/editor/editor-startpage.png)

The start page keeps the first actions explicit:

- open one existing authored window asset
- create one new window from scratch
- launch the integrated tutorial
- reopen one recent source window quickly

## Open existing assets

Use **Open window** from the start page or **File > Open window asset...** from
the menu bar to browse one authored window JSON under one repository example
asset tree, such as `examples/demo/assets/windows`.

The editor opens source assets under `examples/*/assets` and never auto-loads
staged `_Exec` copies, so you stay on the authored files that belong under
version control.

![Loaded editor workspace](../images/editor/editor-asset-loaded.png)

Once one window is loaded, the normal authoring workspace takes over:

- the page tree mirrors the authored window hierarchy
- the page preview stays centered on the active page
- the right inspector follows the current selection
- the shared filter helps you jump between pages and reticles without leaving the workspace

Widget text fields accept Enter or a click outside the field. Escape restores the original text. Instance overrides and shared defaults are edited separately.

## Authoring model

To resize a page reticle, drag a corner handle. A click or slight pointer jitter
leaves its scale and Undo history untouched. One resize drag takes one Undo step.

The editor writes text and time alignment (`left`, `center`, `right`) directly
into the asset model, matching what both the preview gizmos and `mfd_window`
render at runtime. It keeps one shared editor-only visible grid, snap toggle,
and logical grid step across the page preview, reticle studio, Widget Studio and
Container Studio **without**
serializing those preferences into the authored JSON.

The **API LEVEL** selector is available both in **Create new window** and in the
Window inspector. It exposes `0 — Legacy` and `1 — Containers + Widgets`. Older Window files with no
`apiLevel` load identically; saving writes `apiLevel: 0` explicitly. Unsupported
or malformed levels are rejected before the document can be edited. The level
is part of the Window snapshot used by the existing Undo/Redo workflow.

At LEVEL 1, **Containers** is the third collapsible left-sidebar section, below
Pages and Reticles; **Widgets** is the fourth section. Both remain visible on
empty LEVEL 1 Pages, but an empty section keeps only its compact header, toolbar
and empty-state row. A populated sibling receives the remaining height instead
of being squeezed by an unused fixed split. The [widget library](./widgets.md) supports shared definition
authoring, import/export and independent instances. If the container editor extension is missing or incompatible, the
section is read-only and explains the problem. Downgrading a Window that owns
containers or widgets requires explicit, counted confirmation; deletion and the level change form
one undoable operation. See [API LEVEL 1 containers](./containers.md).

Selecting a widget, shared widget definition or container keeps the Page preview
visible: the selection is outlined on the Page, gets its move/resize gizmo there,
and the right inspector shows its properties. To isolate it, **double-click** it in
the sidebar or on the Page, use the open-in-studio icon of its sidebar section, or
the **Open in ... Studio** action at the top of the inspector. These studios retain
the reticle workflow's independent wheel zoom, right-drag pan, recenter control,
View options and right inspector. Widget instances can be moved/resized directly;
Container Studio renders only the selected subtree and lets a visible descendant
become the next focus. The studio header shows **Page > Container Studio > id**
with a back arrow; the back arrow, **Esc**, or **Return to Page preview** from View
or the canvas context menu returns to the Page with the same selection and Page
camera. Opening or leaving a studio never creates an Undo step.

The Page-preview pointer-and-response-ring tool enables session-only widget test
mode. While armed, the left button executes the same button, toggle, checkbox,
radio, slider and knob transitions as the runtime; wheel zoom and right-drag pan
remain available. Test values are never serialized, never enter Undo history and
are discarded when the mode is disabled. This keeps semantic testing separate
from widget selection, move and resize gestures.

## Responsive shell

The central workspace keeps priority. Narrowing the window first compresses,
then auto-collapses the sidebar and inspector instead of blocking the resize.
Auto-collapse is temporary and never changes saved panel widths; use the **View**
menu or widen the window to bring panels back.

Inspector fields keep labels in a stable left column and controls in a flexible
right column. Collapsible groups use quiet rounded tonal headers, while selected
content and active tools use brighter state layers. The preview toolbar floats as
an elevated borderless pill above the canvas and uses a filled circular state for
armed one-shot tools. Sidebar, workspace and inspector panes use surface tone and
spacing rather than nested outlines to establish hierarchy.

In the fully loaded workspace, the left sidebar exposes pages and reticles, the
center keeps the preview tools visible, and the right inspector follows the
current selection. This is the recommended layout for authoring and for the
focused screenshots used below.

## Navigation sidebar

![Page sidebar controls](../images/editor/editor-sidebarpagecontrols.png)

The top half of the sidebar is where page authoring stays anchored:

- the shared filter narrows the visible page and reticle lists from one query
- the page tree keeps the authored window, page file, and page-local instances visible
- the selected page stays highlighted in the tree and mirrored in the inspector
- the quick-action row keeps the most common page actions close to the tree

To rename an existing page, select it and edit **Page settings > Name** in the right
inspector. Press Enter or **Review rename...** to open the global rename review.
Alternatively, use the pencil icon or **Page > Rename current page globally...**.
The new name is not applied until the review confirms all references and
collisions. If confirmation is disabled, the popup shows the scanned assets root
and the wrapped reason next to the button; it names the file and the reason. Save
the source window and page assets if they have not been saved yet.

A confirmed global rename of a page or a reticle template is written to disk at
once. It cannot be undone with **Ctrl+Z**, and it clears the Undo and Redo history
of the session: an older step would bring the previous name back into the open
window only, and the next Save would then break the other windows that already
use the new one. Both review popups say so before you confirm.

The review shows a plan computed when the popup opened, when you last changed
the new name or the **Rename template JSON file too** option, when you click
**Rescan**, when the editor window comes back to the foreground after you
worked in another program, and after a successful Save, Undo or Redo. A refusal caused by a file on disk therefore goes away
once that file is fixed: return to the editor, or click **Rescan**.

The asset tree is scanned once more when you confirm. If the plan found then is
not the one displayed (other files to modify or to delete, other references, a
refusal that appeared or disappeared, or another refusal reason), nothing is
written: the popup shows the new plan with the notice *The assets changed since
the review. Check the plan and confirm again.* A rename is executed only when
the plan computed at the click is the plan you reviewed.

The page import review (**Import page**) follows the same rules: one scan of the
source folder per request instead of one per frame, **Rescan**, a new scan when
the editor window regains focus, and a comparison when you confirm.

A new page name or template id must be a name that Save accepts. It cannot be
`.` or `..`, contain `< > : " / \ | ? *` or a control character, end with a
space or a dot, or be a reserved device name such as `con`, `nul`, `com1` or
`lpt1`. The name is judged as typed: a name that ends with a space is refused,
not trimmed. With **Rename template JSON file too**, the renamed file always
stays in the reticle library folder of the window.

A new template id must also be free. The rename is refused when another template
of the open window already uses it, saved or not, and when a template file under
the scanned tree already answers to it. A template file without an `id` field is
known by its file name, exactly as when the window is loaded.

A global rename writes files at once, so the saved files and the open window
must agree on what it touches. It is refused, with a reason that starts with
**Save or reload the current window** or **Save the current window**, when:

- a page of the open window still references the renamed template on disk but
  no longer in the editor (an instance deleted and not saved yet);
- a page that uses the renamed template in the editor also uses a reticle
  template or a widget definition that is not saved yet: the rename writes that
  page from the editor, and the saved window would reference a missing file;
- the saved JSON of a page of the open window cannot be read and may still
  reference the renamed template;
- the saved window file does not list the renamed page yet, or its page list
  cannot be read;
- a page that only the saved window still lists (removed in the editor and not
  saved yet) already carries the new page name, or cannot be read.

Cancel the review, save or reload the window, then open the review again. Other
unsaved edits do not block a rename. A reticle rename writes the pages of the
open window that use the template from the editor, so their unsaved edits are
saved with it; a page rename only changes the name fields of the saved files.
The check covers the existence of the templates and widget definitions those
pages use, not their content: save first when such a page depends on an unsaved
change made inside another template, for example an instance that clips with a
primitive just added to its template.

Global page and reticle renames scan one asset tree, resolved in this order:

1. the nearest parent folder named `assets`;
2. the folder passed with `--asset-directory`, when it contains the renamed file;
3. the authoring tree of the open window: the parent of its `windows` folder, or
   the window folder itself when it is not named `windows`.

Your own projects therefore do not need an `assets` folder. A drive or filesystem
root is never used as the scanned tree. A window stored at the root of a drive, or
in a `windows` folder directly below it, has no authoring tree, so rule 3 does not
apply and the rename is refused: the review names the scanned root the file lies
outside of (the `--asset-directory` folder, or the example tree when none was
given), or says that this root does not exist. When `--asset-directory` is itself
a drive or filesystem root and no rule above applies, the review shows **Scanned
assets root: (none)** and says why. Keep such a project in a folder.

The scan is bounded. It enumerates at most 20,000 files and folders, reads JSON
files of at most 16 MiB (the size limit of the loader) and at most 64 MiB of JSON
in total. A larger JSON file is reported as a scan error on that file, and a tree
above the other two bounds as a scan error on the scanned root; both block the
rename, because references could be missing from the review. Keep the window, its
pages and its reticles in a dedicated folder rather than in a folder shared with
unrelated files.

The scan never skips a part of the tree in silence. Each of the following is a
scan error on the scanned root that names the folder or the link, and blocks the
rename like a bound reached:

- a folder that cannot be opened (no read permission, a share that is not
  reachable) or whose listing fails part way; the other folders are still
  scanned, so the review lists everything else it found;
- a symbolic link or a Windows junction that leads to a folder. Such links are
  never followed: they may lead out of the project, back into it, or into a
  folder that other projects share and that a rename would rewrite without
  scanning those projects. Move the files behind the link into the scanned tree,
  or remove the link, then rename;
- an entry whose type or link target cannot be read.

A link named `*.json` whose target does not exist is a scan error on that link
("Symbolic link to a missing target ..."): the file it names may be a window that
is only unreachable for now. Restore the target or remove the link. Dangling links
with any other name are ignored, like every file the scan never reads. A link
named `*.json` that leads to a file is read like that file, but a rename that
must rewrite or delete it is refused (see [Symbolic links](#symbolic-links)).

Page import and **Highlight usages** read the same bounded scan and say so when it
was cut short, which includes a folder that could not be read and a link to a
folder. Importing a page that uses reticle templates is refused when the
scan of its source folder did not reach the end of the tree: the reason shown is
the scan error and the folder, not a missing template. Put the page and its
reticles in a dedicated folder and import again. A page that uses no reticle
template does not depend on that scan and is not refused for it. When the scan
was cut short, the usage panel of the Page preview adds *This list may be
incomplete: other pages may use this template* followed by the scan error, and
reads *No scanned page uses ...* instead of *No page currently uses ...* when it
found none: pages of other windows may use the template without being listed, so
do not delete it on that basis.

Apart from the bounds and the unread folders and links above, which always block,
a scan error blocks the
rename only when it can hide a reference to the renamed asset: the file could not
be read or one of its reference lists is malformed, and its content mentions the
page file or the template being renamed. Invalid files
that never mention the renamed asset are listed under **Warnings** and left
untouched. Defects that cannot hide a reference, such as an image primitive
without a file, never block: a reticle rename lists them under **Warnings**, and a
page rename lists those found below a `windows` folder and ignores the others.

An invalid file is judged by its content, never by its folder or name: a broken
JSON may be a window or a page wherever it is stored. JSON string escapes are
decoded before the search, so a name spelled with unicode escapes or escaped
slashes still counts as a mention. A file that cannot be decoded reliably (binary
or UTF-16 content, a truncated escape) blocks the rename until it is fixed. When
the renamed file name contains non-ASCII letters, only an invalid file whose
content is pure ASCII is treated as unrelated.

The refusal states what is known. It quotes the name found in the file ("it
mentions ..."), or says that the file could not be checked, or, when the scan was
cut short, that references may be missing from the review; in that last case
the scanned root is named and no single file has to be fixed.

The **Pages** and **Reticle library** headers show live counts of entries passing
the current filter, and a line near the filter surfaces pending validation
problems (click it to open the Problems panel).

The filter box matches page and reticle names by default; on an API LEVEL 1
Window it also matches container names and identifiers and widget identifiers.
Prefix the text to aim one section:

- `page:` - pages only
- `reticle:` - reticles only
- `problem:` - only entries that still have validation issues
- `container:` - containers only (API LEVEL 1)
- `widget:` - widgets only (API LEVEL 1)

In the **Containers** tree a matching container is listed with its whole
content and the containers that own it; a matching widget is listed with the
chain of containers that owns it, and those branches are opened while the
filter is active. The **Widgets** list shows the same matches. Filtering never
changes the document and is not an Undo step.

Container names, container identifiers and widget identifiers are shown exactly
as authored, including `#` characters, and every row stays selectable whatever its
identifier contains. The **Place in** target of the widget catalogue belongs to
the Page it was chosen on: container identifiers are unique inside one Page only,
so on another Page the target is the Page root until you choose a container there
(see [Widgets](widgets.md)).

The branch holding the current selection stays expanded, and the first filtered
match opens automatically so results never hide behind a collapsed page.

The sidebar container itself never scrolls: **Pages**, **Reticle library**,
**Containers** and **Widgets** each own their scroll region so only the long list
under the pointer moves. Splitters appear only between populated peers; persisted
fractions are restored when both sections contain data again.

![Reticle library controls](../images/editor/editor-sidebarreticlecontrols.png)

The lower half keeps the library reticles separate from page instances:

- the library list stays reusable across every page of the current window
- selecting one template opens its shared definition without mutating page-local ids
- the lower quick-action row keeps library-specific actions near the template list

To rename a **shared library reticle template**, select it, edit **Template id**
in the right inspector, and press Enter or **Review rename...**. The pencil icon
and **Reticle > Rename selected library reticle globally...** open the same
review dialogue. Confirm only after checking references and the optional
**Rename template JSON file too** setting. Cancel leaves the template and its
page references unchanged. The page-local reticle instance id is different
from the shared template id. An invalid JSON file elsewhere in the asset tree
blocks the rename only when it mentions the template id or its JSON file; other
invalid files are listed as warnings and left untouched.

The rename rewrites every reference found in the scanned tree: page reticles,
every entry of a page `strobes` list, dynamic reticle bindings, and widget
definition visuals that instantiate the template. If a planned file can no longer
be rewritten when you confirm, nothing is written and the status bar names the
file; the popup stays open and shows a plan computed again from the assets.

Click a text or time primitive on a page reticle to open its instance override. The **Primitive** selector in **Text & time overrides** also lets you search by ID. The canvas outlines the chosen primitive when gizmos are visible.

Clear **Visible** on a page reticle to hide its drawing, name and selection handles. Select it in the page tree to show it again.

## Page preview toolbar

The page-preview header carries a compact glyph toolbar to the left of the help
(`?`) button:

- **Zoom box** - arm it, then drag a rectangle over the preview to zoom the page
  camera onto that region (same result as the mouse wheel, framed precisely).
- **Smart select** - arm it, then drag a rectangle to add every reticle inside it
  to the selection. With a layer focused in the layer inspector the pick is limited
  to that layer; in full view it spans every visible layer.
- **Fit to page** - scale and recenter the drawn reticles so their bounding box
  fills the page border. It is a single undoable step (`Ctrl+Z`).

Zoom box and smart select are one-shot: after a drag (or `Esc`) they disarm and the
left button returns to normal selection and dragging.

## Integrated tutorial coach

The guided flow contains 39 ordered steps. Its coach is a bounded, scrollable
panel: it keeps the current step, stage progress and required action readable
without consuming the entire preview on a short window. Target halos use the
same editor palette, stay inside the viewport work area and move around the
target when the preferred side has insufficient room. Starting the tutorial
temporarily opens the inspector sections needed by the current target without
overwriting the user's persisted inspector preferences.

## Reticle studio

![Reticle studio](../images/editor/editor-reticlestudio.png)

Opening one library reticle replaces the page preview with the reticle studio:

- the center canvas focuses one shared template at primitive level
- primitive labels and handles make geometry edits explicit
- the right inspector edits default appearance plus the primitive list
- the left library remains available so you can jump to another shared template quickly

You can type into one text primitive and select the next without pressing Enter. Each primitive keeps its own text.

For a selected **Line**, the blue **1** marks **Start** and the amber **2** marks **End**. Drag the original handles to edit the line. Toggle **Show endpoint markers** in the inspector to hide the numbers.

A text primitive offers four **Decorations** toggles in **Stroke & fill**: **Box**, **Cross**, **Underline** and **Strikethrough**. They can be combined, follow the text when it moves, rotates or changes content, and are drawn with the stroke color. In a multi-line text, **Underline** and **Strikethrough** are drawn for the first 16 lines only; **Box** and **Cross** always cover the whole block, as the tooltips say. When a decoration is enabled and **Use stroke thickness** is off, a **Thickness** field sets the width of the decoration lines. Each toggle is one undo step and updates the page and strobe instances of the template.

Primitive IDs must be unique within a template. Press Enter or leave the ID field to commit a rename. The editor updates clipping references and the loaded page and strobe instances. In a widget working visual, **Apply edited visual** commits the corresponding binding names.

Use the trash icon on a primitive’s row, press **Del** while the primitive is selected, or right-click the studio canvas and choose **Delete primitive**, to delete it. **Del** removes only that primitive; the whole template is deleted only when the template itself is selected, and the context menu shows the **Del** shortcut next to the entry it would run. If you remove the selected primitive, the inspector returns to the template. Undo restores the deleted primitive. When applying an edited widget visual, bindings to deleted primitives are removed; surviving bindings are retained.

**Del** is ignored while a popup, a context menu or a modal dialog is open, and while a text field has the keyboard: it never deletes something in the document behind a dialog.

The same rule holds for every shortcut that changes the document, the selection or the files. While a popup is open (a modal dialog such as a rename or import review, a menu, a context menu, a combo list or a color picker), **Ctrl+S**, **Ctrl+Z**, **Ctrl+Y**, **Ctrl+Shift+Z**, **Ctrl+X**, **Ctrl+V**, the arrow keys and the **Esc** actions of the workspace (leave fullscreen, a focused studio, a layer focus or a selection) are ignored; close the popup first. **Ctrl+C** and **F11** change neither the document nor the files and still work. A text field keeps its own **Ctrl+Z**, **Ctrl+Y**, **Ctrl+X**, **Ctrl+C** and **Ctrl+V**, inside a popup as well. While a text field outside a popup has the keyboard, **Ctrl+S** is the only workspace shortcut that still acts: it commits a pending inspector text edit and saves.

Use the trash icon beside **Point N** to remove that vertex from a polyline. The remaining vertices keep their order. An open polyline ends at its last vertex. The trash icons become disabled at two vertices.

Widget visual states reuse this exact primitive editor: **Edit visual in Reticle
studio** opens a working reticle, and applying the result returns to Widget Studio.

## Validation problems

A line near the sidebar filter surfaces pending validation problems; clicking it
opens the docked **Problems** panel. Opening an asset that still has validation
problems reveals that panel automatically so an invalid asset never loads silently.

## Fullscreen preview

![Fullscreen preview](../images/editor/editor-fullscreen.png)

Fullscreen preview hides the surrounding editor chrome so the page canvas keeps
priority. Use it when you want to inspect placement, labels, or the active page
composition without the sidebar, inspector, minimap, or docked helper panels
competing for space.

## Color controls

All authored colors use the same current-color button, including creation dialogs, page titles and external-stream replacement colors. Click it to open the standard RGBA selector with exactly eight preset shortcuts on the right. Both RGBA edits and presets apply immediately; click outside or press Escape to close. Each continuous edit can be undone in one step. See [Color presets](../reference/colors.md#editor). The guided progress-bar exposure step teaches opening the selector, choosing Yellow, observing the preview and closing the selector.

Window titles and time formats commit on Enter or when leaving the field. Escape cancels the edit. An invalid time format leaves the previous value and Undo history intact.

## External change detection

While a window is open the editor watches its authored files (window, pages,
reticle templates, widget definitions and their images) and shows **Files changed**
when another program edits, removes or restores one of them. It reports a changed
timestamp or size, a disappearance or reappearance, and a content change that
keeps the same timestamp and size.

Periodic surveillance filesystem access happens on one background worker, never
on the editor thread. Once per second the editor collects the outcome of the
previous surveillance cycle and schedules the next one. A cycle is bounded and
does two things:

- It checks the timestamp and size of up to 2,048 files, which costs about one
  microsecond per file. Every file of a project of up to 2,048 files is checked
  every second, so an ordinary edit, one that moves the timestamp or the size, is
  shown within about two seconds. A larger collection is covered round-robin:
  N files take `ceil(N / 2048)` cycles.
- It reads again and compares the content of up to 64 files whose timestamp and
  size did not change. This is what detects an edit that keeps the size and
  restores the timestamp. These reads are paid from a byte credit of 512 KiB per
  cycle that nothing else spends; unused credit carries over, up to 512 KiB +
  4 MiB, so a file of the largest compared size waits at most eight cycles.

New references (a file watched for the first time without a known revision, such
as an image after opening a project, and a file whose timestamp or size just
changed) are read from a separate allowance of 4 MiB per cycle, so they never
delay the comparison above, however often you save and however large your images
are. A Save does not read images again: a file that stays watched keeps its
reference.

**Guarantee.** For N compared files holding S bytes, every file is compared
again within `ceil(N / 64) + ceil((S + 4 MiB) / 512 KiB) + 3` cycles, whatever
the other files do and however often you save, plus one second to show the
result. A save that lands while a cycle is running cuts that cycle short and adds
at most one cycle. For files of about 5 KB on average this is 16 seconds for 100
files, 39 seconds for 1,000 files and about 4.5 minutes for 10,000 files.

**Typical.** When 64 files fit in 512 KiB (files under 8 KiB on average), the
64-file budget sets the pace: an edit of the file the comparison has just passed,
the worst position, is reported after `ceil(N / 64)` cycles. Measured: 2, 16 and
157 cycles for 100, 1,000 and 10,000 files, that is about 3 seconds, 17 seconds
and 2.6 minutes with the second to show the result. An edit at a random position
takes half that on average. With larger files the byte credit sets the pace
instead, up to the guarantee.

Both sweeps keep their position when you save. Measured on a Linux test machine
(two cores, warm cache, optimized build, median of 40 cycles), an unchanged
project costs, per second, about 0.6 ms of background CPU time for 100 JSON files,
1.3 ms for 1,000 and 3 ms for 10,000, and about 0.4 MiB of reads. The editor
thread does no filesystem access for the surveillance; handing the file set over
after a Save costs it about 0.1 ms for 100 files, 1 ms for 1,000 and 16 ms for
10,000 (median of 5), once per load or Save: about one frame at 10,000 files.
Slow reads, such as a network drive, delay detection without slowing the editor.

These figures come from `mfd_editor_watcher_benchmark`, built with the tests and
run with `ctest -L benchmark` (it is excluded from the CI presets) or directly as
`mfd_editor_watcher_benchmark <examples folder> [file count...]`. It builds its
trees from the JSON files of `examples/`, so the file sizes are those of real
projects. Build in Release to compare with the figures above.

Files above 4 MiB are compared on existence, timestamp and size only; that limit
is enforced while reading, including for a file that grows during the read. A
file that exists but cannot be read (another program holds it) keeps its previous
content baseline and is compared again on a later cycle.

Window, Page, reticle template and widget definition baselines come from the
actual JSON bytes parsed during an authoring load, or the verified bytes staged
by a successful Save or global rename. Their timestamps are captured before
reading or before promotion, respectively. No extra content read is needed to
establish these references, so opening or saving a project reads none of these
files again. The worker compares their timestamp and size from its first cycle
and their content when the content comparison reaches them, within the bound
above: an edit made between the load or save and that moment is reported, never
taken as the new reference. Unchanged authored JSON revisions survive a partial
rename; failed operations do not establish a new reference and do not re-arm the
surveillance. A file without a revision, such as an image, takes its first
reference on the worker the first time it is watched: timestamp, size and content
together, in cycles that run back to back right after the load, so that an edit
cannot slip in before the reference is taken. After that, a Save, a global
rename, a reload or opening the same project again keeps the reference the worker
holds for every file still watched that the operation gives no new revision (an
image, for example), so an edit made just before is still compared with the state
from before the edit and reported. A file watched for the first time takes its
reference as described above.

One external edit is reported once. When **Files changed** appears the worker
already watches from the reported state, and the editor drops the references it
held, whatever you answer: **Keep editing**, or a reload that fails, is not
followed by a second prompt for the same edit at the next Save or global rename.
From then on the files the editor writes get fresh references, and the others
keep the reference the worker holds, which is the reported state. A later
external edit is reported as a new one. An edit the worker has seen but whose
**Files changed** was not shown yet when you save, or that the Save interrupted,
is shown after the Save, unless the Save wrote that file: surveillance is not a
concurrent-writer lock, and an explicit Save overwrites the external edit. On a slow or unreachable network
drive detection is delayed but the editor stays responsive; closing the editor
waits for the single file being read.

## Recovery snapshots and rename failures

Recovery snapshots keep their existing filename and JSON bundle format. A new
snapshot is serialized, written to an adjacent temporary file, flushed, closed
and verified before replacing the committed snapshot. Failed writes or
replacement leave the previous snapshot intact. The status bar reports the
failure and another attempt is deferred for 30 seconds; only a successful
replacement resets the autosave success timer. Restore and clean-exit retention
rules are unchanged. Atomic replacement gives reader-visible consistency, not
a guarantee against power loss.

A snapshot never outlives the state it describes. A confirmed global rename
rewrites it at once when the document has unsaved changes, so they stay
recoverable under the new names, and removes it otherwise; it is also removed
when that rewrite fails. Opening or reloading a window, **Discard and reload**
included, removes it, except while the **Recover session** prompt of the previous
session is still waiting for your answer. Without these rules, **Recover** after
an abnormal exit would write back a page name, a template id or changes that the
other windows of the project no longer agree with.

Document Save, recovery-bundle restoration, and global page/reticle renames
share the same transactional writer. They stage and verify every changed file
before modifying live assets. Original files are backed up, new contents promoted, then obsolete
reticle files removed. The in-memory document and file layout change only after
that transaction succeeds. A handled failure rolls back the changed files.
If rollback itself fails, the error lists the affected target and retained
`.mfd_backup_*` file: preserve those files, close the editor, and restore the
listed originals before reopening the asset tree. These multi-file operations
are not crash-atomic and assume no concurrent external writer. Primary errors and
secondary restore/removal errors are reported together. A cleanup error after
all promotions explicitly says **Assets committed** and retains the affected
transaction paths; it never rolls back a transaction whose backups were already
partly cleaned. Preserve any reported backup until the document is verified.

For a global rename such a cleanup error is a warning, not a failure: the files
already carry the new name, so the open window is renamed too, the Undo history
is cleared and the surveillance takes the written files as its references. The
status bar shows the usual summary followed by **Warning: Assets committed, but
transaction cleanup was incomplete** and the files that were left behind. A
rename whose transaction was rolled back still changes neither the files nor the
open window. Save reports the same cleanup error as a failed save.

### Symbolic links

The transactional writer never writes or deletes a file through a symbolic link.
Renaming a staged file over a link replaces the link itself: it becomes a separate
regular file, and the file it led to keeps its old content. A rollback that
restores a backup over the link does the same.

Save serializes the window, every page, every reticle template and every widget
definition of the window, edited or not, but only a file whose bytes change is
written. A file that already holds exactly the serialized bytes (read through the
link when it is one) is left as it is, with its modification time: a template
shared between projects through a link does not block the Save of a window that
did not change it.

Every file is written where the system opens the path the document names, never
at another file. A widget definition is written at the path its page names, like
pages and templates, not at the file a link there leads to. A path such as
`pages/../widgets/lamp.json` keeps its `..` when `pages` is a link: on Linux and
macOS, `pages/..` is then the parent of the folder the link leads to, and folding
the path to `widgets/lamp.json` would name another file. Windows folds `..`
before it follows links, so there every program, the loader and Save included,
opens `widgets/lamp.json`, and the link before the `..` is not seen (not verified
on Windows). A definition that no page uses any more is written at the path it
was loaded from; the loader keeps that path, link included, when a link lies on
it. Relative image paths in a definition are written against the folder of the
file that was read, as the loader reads them, so a definition reached through a
link that nobody edited keeps its bytes and does not block Save.

Before anything is staged, Save, a global rename and a widget asset write refuse:

- a file to write (whose content changes) or to delete that is a symbolic link,
  dangling or not. The message names the link and the file it leads to:
  *'...' is a symbolic link to '...'*. Nothing is written and the open window
  keeps its unsaved changes: replace the link with the file itself (or remove
  it), then save again;
- a folder between the asset root and such a file that is a symbolic link, a
  junction or any other entry that is not a plain folder. A global rename uses
  the scanned assets root; Save and **Recover** use the authored asset root of
  the window (the nearest folder named `assets`, else the parent of its `windows`
  folder, else the window folder). The root is recognized whatever its spelling
  (`.`, `..`, a link above it, or its resolved form). The root itself and the
  folders above it are not checked, so a project opened through a link to its
  folder still works. A
  file behind a linked folder that keeps its bytes is not written, so it does not
  block Save. Save creates a missing folder only once this check has passed.

The rename review shows this refusal before you confirm, with the message of the
writer, so a reviewed rename is not refused afterwards for a link that was
already there. A page rename is also refused when a window lists the renamed page
through another path that leads to the same file, such as a link to the page:
renames find windows by the page path they list, so that window would keep the
old name. Replace the link with the file itself, or make the window list the page
file directly, then rename again. A `*.json` link that the rename does not need
to rewrite is only read, and stays as it is.

Hard links are not detected when a file is written: the name written gets the new
content and the other names of the file keep the old one. On Windows, junctions
and other reparse points are refused as far as the standard library reports them
as something other than a plain file or folder; this has not been verified on
Windows. Recovery snapshots are not assets and are not checked.

A widget definition that no page uses any more and that was loaded through a link
to a folder, with no `..` after that link, is known by its resolved file only.
It is written there, in place: no link is replaced and no other file is written,
but the folder link is not reported.

The links are checked once, before the first file is staged. A link that another
program creates during the few milliseconds of a save or a rename is not detected:
the editor assumes that no other program writes the project while it saves.

Undo and Redo keep the same history and selection semantics. When their history
stack is empty, the editor reports that immediately without copying the document.
Opening a window and confirming a global rename both empty the history.
