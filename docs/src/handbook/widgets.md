# API LEVEL 1 widgets

Widgets and Containers belong to **API LEVEL 1**. They extend the existing
SDK, renderer and command/feedback envelopes; there is no LEVEL 2 or second
transport. The host owns the window, graphics context, ImGui context and scene.

## Integration checklist

Start with the executable widget example before adapting its assets:

```powershell
cmake --preset vs2022-win32
cmake --build --preset debug-win32 --target mfd_window mfd_editor apilevel1_widgets_client
.\Scripts\Start-APILevel1Widgets.bat
```

For another application:

1. Set `"apiLevel": 1` on the Window and configure both command and feedback
   transports. Widgets need feedback for user intent even when commands work.
2. Create each reusable definition under `widgets/` in the editor, or copy and
   adapt a shipped definition. Keep its required `normal` visual and referenced
   images inside the asset root.
3. Add Page instances whose `definition` paths are relative to the Page file.
   Add `children` edges with `"kind": "widget"` when a container owns them.
4. Set `"exposed": true` only when a generated typed handle is required.
   Private widgets remain interactive through their numeric feedback identity.
5. Run `client_api_generate_ui(...)`, compile its generated header/source, and
   deploy the matching `.generated.map` beside the Window JSON.
6. Link the client with `mfd::client`; poll feedback, process intent, update the
   authoritative property and acknowledge the same `requestId` in one batch.
7. Deploy both `mfd_containers_api1.dll` and `mfd_widgets_api1.dll` beside the
   runtime. The editor additionally needs both corresponding editor DLLs.

The Page side of a shared definition is deliberately small:

```json
"widgets": [
  {
    "id": "FuelValve",
    "definition": "../widgets/valve.json",
    "position": [0.0, 0.0],
    "exposed": true,
    "overrides": {"checked": false}
  }
]
```

A container owns that instance with a typed edge:

```json
"children": [{"kind": "widget", "id": "FuelValve"}]
```

The complete generator/staging setup is
[`examples/apilevel1/widgets/client/CMakeLists.txt`](../../../examples/apilevel1/widgets/client/CMakeLists.txt),
and its feedback loop is
[`examples/apilevel1/widgets/client/main.cpp`](../../../examples/apilevel1/widgets/client/main.cpp).

## Assets and independent instances

A reusable `widgets/*.json` definition has `schemaVersion: 1`, an `id`, a
semantic `type`, `preferredSize`, `hitRegion`, `range`, `defaults` and `visuals`.
Supported types are `button`, `toggle`, `checkbox`, `radio`, `slider`, `knob`,
`gauge`, `progressBar`, `indicator`, `numericDisplay` and `label`.

Page `widgets` contain independent instances. `definition` is a relative path
from the Page file. An instance has its own `id`, position, optional size,
visibility, enabled state, exposure and optional `overrides` for `checked`,
`warning`, `value` and `text`. Editing a shared definition updates all its
instances while preserving their explicit overrides. Duplicating an instance
shares its definition; duplicating a definition makes a new asset.

```json
{
  "id": "ModeA",
  "definition": "../widgets/toggle.json",
  "exposed": true,
  "overrides": {"checked": false}
}
```

Definitions use booleans for checked/warning, a floating-point value with finite
minimum/maximum/step, integer decimal places (0–9), text (4096 UTF-8 bytes), and
enumerations for type/state/binding. They do not execute scripts or contain
application business logic. Radio group exclusivity is decided by the client.

## Shared layout

Root instances use Page coordinates. Parent ownership is explicit:

```json
{"id": "Panel", "children": [{"kind": "widget", "id": "ModeA"}]}
```

An omitted child `kind` still means container. Widget leaves use the same
Canvas, Linear, Grid, Overlay, fit-content, resize, scrolling and clipping
kernel as containers. Their preferred size participates in fitting and scroll
bounds. Children inherit ancestor visibility and enabled state. Parent placement
owns resize mode, alignment, grid row/column/span and render order.

Limits are 4096 containers and 4096 widgets per Page, 8192 ownership edges and
64 container levels. Widget leaves do not consume another container nesting
level. IDs must match references exactly; normalized duplicates are rejected.

## Visuals and hit region

Each definition has a required `normal` visual and optional `hover`, `pressed`,
`checked`, `disabled`, `warning` and `pending` variants. Priority is disabled,
pressed, pending, warning, checked, hover, normal; absent variants use normal.
Visuals reuse the existing reticle/primitives model, including image resources.
Numeric bindings target an existing primitive's text, rotation, scale, position
or visibility. Numeric text uses fixed decimal formatting; other text bindings
use confirmed text. The logical hit rectangle is independent of painted shapes.

The folder icon in the sidebar's **Widgets** section shows the **Definition library**
inline, below the Page instances, instead of a floating window. It creates, imports,
searches, duplicates and exports shared definitions without inserting them.
Clicking a definition or an instance selects it and routes its shared or Page-local
properties to the right inspector while the Page stays visible; double-click, the
open-in-studio icon or **Edit in Widget Studio** opens **Widget Studio** in the
central workspace.

Placing an instance never depends on what is selected while browsing the catalog.
**Place in** shows the explicit target: the Page root or one container. It follows
the last container you selected (selecting a definition does not change it) and can
be changed before **Place on Page**. If that container is deleted meanwhile, nothing is
inserted and the target falls back to the Page root. Dragging a definition onto the
Page inserts the instance where it is dropped, in logical Page coordinates and
snapped to the shared grid when **Snap to grid** is on. When the target is a Canvas
or Overlay container, the drop point is converted to the position relative to that
container, so the instance still lands under the pointer. A Linear or Grid target
places the instance itself and the drop point is not used. Each placement is one
Undo step.

A drop either inserts the instance at the drop point or changes nothing. Under the
Page root, a Canvas or an Overlay the editor resolves the layout again after the
move and accepts the drop only when the instance center is on the point: within
0.00001 Page unit on each axis, a tolerance multiplied by the largest coordinate
involved on that axis when that coordinate exceeds one unit. A drop far from the
origin on one axis therefore gets no extra tolerance on the other. When the point
cannot be honoured (for example a position outside the authored coordinate range,
or a layout that cannot be evaluated), no instance is created, the selection and
the Undo history are left as they were, and the status bar gives the reason.

Some targets move with their content: a fit-content Canvas that its parent holds by
an edge, a proportional chain under a fit-content ancestor, or a scroll offset
authored beyond the current content. Moving the instance then moves, resizes or
scrolls the target as well, so the first move can miss the drop point. The editor
repeats the move by the remaining distance, at most four times. If the instance is
still off the point, for instance because the target follows it as far as it moves,
the drop is refused like any other point that cannot be honoured.

The fit-content Canvas is the case met in practice. A drop into it is refused when
the dropped widget would set the extents of the Canvas, that is when it would not
fit inside the current bounds of the Canvas, and the Canvas is placed by a Linear
container or by a Grid cell aligned Start or End. An empty fit-content Canvas is in
that case unless its minimum size already holds the widget. The drop is accepted
when the Canvas is already larger than the drop, or when the Grid cell is centred:

| Parent that places the fit-content Canvas | The widget would set the Canvas extents | The Canvas is already larger than the drop |
|---|---|---|
| Linear, any alignment | refused | placed |
| Grid, cell aligned Start or End | refused | placed |
| Grid, cell aligned Center or Stretch | placed | placed |
| Canvas or Overlay | placed | placed |

The table is for a drop that moves the widget on both axes; the rule applies to
each axis on its own. A Linear container holds its children by their start along
its direction, whatever its alignment, and its alignment decides the other axis as
a Grid cell alignment does. A drop that moves the widget only along an axis on which
the Canvas is centred or stretched is therefore accepted. When a drop is refused, use
**Place on Page**: it still inserts into such a target; set the position afterwards
in the inspector.

Widget Studio initially fits the selected widget, then keeps an independent camera:
the wheel zooms around the pointer, right-drag pans, and the recenter button fits the
selection again. Instance widgets expose direct move and resize gestures through
their outline and corner handle; exact values, parent placement, semantic state and
definition fields remain available in the inspector. Grid, Page border, labels and
gizmos are editor-only View options. Right-click exposes the local duplicate/delete,
insert and return-to-Page actions without mixing them into the authored asset.

Widget visuals intentionally reuse **Reticle studio** for primitive-level authoring.
In Widget Studio, select a visual state in the inspector, choose **Edit visual in
Reticle studio**, edit with the complete reticle camera, labels, handles and snapping,
then use the check-mark action in **Widgets**. Applying returns to the originating
shared definition in Widget Studio. The working reticle is retained in the reticle
library. Value bindings are edited beside the shared definition controls.

The instance inspector is grouped by intent: **Instance** (id, parent, visibility),
**Position and size**, **Placement in parent**, **State overrides**, then the
collapsed **Shared definition** section, which is the only place that edits fields
shared by every instance. **Parent** is picked from the Page root and the existing
containers rather than typed. Placement fields follow the parent type: Canvas and
Overlay expose the resize mode (Overlay also the render order), Grid exposes
alignment and row/column/span, and a Linear parent orders children itself. When a
Grid or Linear parent owns the position, Position X/Y is replaced by a short
explanation; hidden values are kept unchanged. **State overrides** shows whether
the text is inherited from the shared definition (with its current value) or
overridden locally, with explicit **Override text locally** and **Reset text to
inherited** actions.

Simple instance-state edits (visible, enabled, exposed and checked/warning/value/
text overrides) use a bounded page-local mutation after field validation and one
undo snapshot; they no longer rebuild or revalidate the complete document.
Structural edits still use transactional page validation. Shared definitions are
validated once per unique definition pointer per page pass, so many instances of
one reusable widget do not repeat the same visual validation work.
Runtime pointer evaluation uses the allocation-free bounded source index and
reuses its active-id scratch buffer; after capacity warm-up it does not recreate
those containers on every input frame.
The Page interaction tool reuses the layout already computed for the current
preview frame. Widget Studio and Container Studio likewise resolve their focused
layout once per rendered frame and reuse it for overlays and pointer input.

Widget visuals are drawn within their ancestor scissor. Legacy Page reticles
remain above the container/widget layer, and layer-local background restoration
redraws the mixed layer. Page-erasure reticle clipping inside a widget definition
is rejected: use container viewport clipping for widget-local clipping.
Pointer occlusion skips invisible/fully transparent primitives, samples cached
image alpha (including staged imports) and respects rectangle/circle/ring outline
interiors. Image masks share the bounded texture cache; masks above 4096 × 4096
or unavailable CPU data conservatively block. Text, complex curves and external
streams currently use transformed bounds, rather than glyph/stream pixel masks.

## Client authority and bounded recovery

Input reports `Pressed`, `Released`, `Activated`, `CheckedChangeRequested`,
`SelectionChangeRequested`, `ValueChangeRequested`, `DragBegin`, `DragEnd` and
`Cancelled`. A request changes transient pressed/pending visuals, never confirmed
checked/value state. Confirm by setting the typed handle's property and calling
`Acknowledge(requestId)` before sending the generated batch. Acknowledge without
a property change rejects the proposal. A stale request ID fails atomically.
Setters cache outgoing intent; they are not remotely synchronized getters.

Every instance, including `exposed: false`, has a Page-scoped numeric ID in the
transport map. Exposure controls only generation of a public typed handle.
`RuntimeFeedbackState::TakeWidgetEvents()` returns typed events; `Matches(event)`
selects an exposed handle. Generic clients route private instances by
`event.pageId`/`event.widgetId` and submit an `UpdateWidgetCommand` using these
numeric IDs and the generated mapping hash. No raw protobuf parsing is needed.

UDP remains best effort. Session/sequence checks reject stale and duplicate
events; queues keep at most 1024 events, identity history at most 4096 entries,
and periodic snapshots repair confirmed-state knowledge. Snapshot work is at
most 64 widgets per pass. An overflowing queue drops the oldest events while
preserving FIFO order for the retained events. The host
releases capture on pointer release, cancellation, focus/page/visibility changes
or its 30-second safety timeout. Pending proposals expire independently after
2 seconds. Clients should resend current authoritative state after reconnecting;
UDP send success is not an acknowledgement.

The editor's pointer test mode is session-only. Changing a definition or an
authored instance override resets the affected preview state and releases its
capture, preventing an old test value from surviving outside a new range.

## Performance guidance

The input path uses bounded scratch storage and avoids rebuilding lookup
containers after capacity warm-up. Numeric visual formatting uses a fixed stack
buffer rather than a stream allocation. Feedback insertion and overflow are
constant time; converting the bounded queue to the public event vector happens
only when the client takes events.

Visual projection and draw data are still rebuilt from current authoritative
state. A widget visual may copy its reticle composition for binding application,
and mixed container/widget interaction can evaluate layout on input and drawing
in the same frame. Therefore:

- share definitions, but keep each visual's primitive count proportional to what
  is actually visible;
- publish live instruments at an application cadence and batch changes, rather
  than sending one command per widget per render frame;
- drain feedback regularly and process all retained events before sending the
  confirmation batch;
- treat the 4096-widget and 1024-event bounds as safety limits, not throughput
  targets;
- benchmark representative pages before introducing caches whose invalidation
  would span definitions, overrides, bindings, containers and scroll state.

## Compatibility, imports and migration

| Content | Runtime requirement | Editor requirement |
| --- | --- | --- |
| LEVEL 0 | Core only | Core only |
| LEVEL 1 without widget instances | Existing container runtime DLL | Existing container editor DLL |
| LEVEL 1 with widgets, even with zero containers | Container runtime plus `mfd_widgets_api1.dll` | Container editor plus `mfd_editor_widgets_api1.dll` |

The widget runtime never depends on the widget editor DLL. Both new ABIs use
explicit versions, capabilities and structure sizes. The existing unsized
`MfdContainerChildV1` layout is unchanged. A missing/incompatible widget module
rejects activation or opening a widget-bearing document before replacing live
state. Container-only assets do not require a widget DLL. Rebuild the shared SDK
for widget C++ APIs; previously distributed editors cannot be patched to preserve
unknown widget fields, so do not save widget assets with old editors.

The widget editor facade (`WidgetEditorAbi.h`) grew without changing its ABI
version, which stays 1. Three members were appended as optional
`struct_size`-guarded tails: the `begin_section` and `parent_picker` callbacks at
the end of `MfdWidgetEditorUiV1`, and the `parent_type` field at the end of
`MfdWidgetEditorDraftV1`. `mfd_editor_widgets_api1.dll` uses a tail only when the
`struct_size` it receives covers it and, for a callback, when the pointer is set:

| Tail | Host that provides it | Host built before it |
| --- | --- | --- |
| `begin_section` | Host-themed collapsible sections; **Shared definition** is a section that starts collapsed | Each section caption is plain text and its fields are always shown; the shared definition opens with the **Edit shared definition** checkbox |
| `parent_picker` | **Parent** is picked from the Page root and the existing containers | The parent id is typed in **Parent (empty = root)** |
| `parent_type` | Placement fields follow the type of the parent container | The type is unknown, as when the host reports `MFD_WIDGET_EDITOR_PARENT_TYPE_UNKNOWN`: every placement field is shown and Position X/Y stays editable |

An older editor therefore remains binary compatible with the current extension
DLL and receives the same controls as a flat list under text captions. A UI table
or a draft shorter than its first published layout is rejected: `draw` returns 0
and draws nothing. In the other direction, an extension DLL built before these
tails accepts the larger structures of the current editor, never calls the two
callbacks and never reads `parent_type`, so it draws its former flat inspector
with a typed parent.

Import checks actual Page content both when planning and executing. Widget-only
Pages require LEVEL 1; missing/unknown/corrupt definitions, escaping paths,
changed source files and missing editor capability reject before mutation.
Definition and binary resource collisions are deduplicated when identical or
remapped deterministically when different. Relative dependency paths remain
inside the asset root (the enclosing `assets` directory, otherwise the Window
folder), including resolved symlinks. Save commits Pages, definitions and staged
resources using the existing recoverable transaction. Autosave preserves staged
binary resources; import does not partially write files.

Downgrade shows per-Page counts of containers, widget instances and edges.
Confirmation removes these instances/edges/visuals in one undo step and retains
shared definitions. There is no automatic static fallback. A legacy-only Page
from a LEVEL 1 Window can still be imported into LEVEL 0.

## Wire, generation and deployment

`extensions/apilevel1/widgets/proto/mfd_widgets.proto` adds
`UserCommand.update_widget = 13` and `FeedbackEnvelope.widget = 5`. Existing
container fields and other tags are unchanged. New commands follow the existing
validation, serialization, generated-ID resolution, dispatch and transactional
batch pipeline. Widget transitions/acknowledgements are retained in order by
`LatestBatchPublisher`, with a 4096-command budget including in-flight work for frames
merged into a waiting one (a frame submitted when nothing is unsent is accepted whole; see
the generated API handbook).

The existing `client_api_generate_ui()` signature is unchanged. Its conditional
widget generator runs for nonempty widget catalogs independently of containers.
All widget routes contribute to the changed Page's map; unused definitions and
empty catalogs do not. Existing assets without widgets retain generated bytes,
IDs and hashes. `--print-inputs` includes referenced definitions and images.
The installed extension script is under `tools/extensions/apilevel1/widgets/generator`.
Both development SDKs include the command, feedback, container and widget source
schemas together in `share/mfd/proto`, preserving their relative imports.

See [the example](../../../examples/apilevel1/widgets/README.md) and
[the authoring walkthrough](../../tutorials/16_author_and_drive_widgets.md).
