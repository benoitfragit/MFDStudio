# Generated Client API

For a client dedicated to one authored window, the generated API is the
preferred surface. It gives typed access to the window display, pages, static
reticles, exposed primitives, strobes, and dynamic reticle sets, while
`CommandClient` remains the transport sender.

Use the generated API first whenever your application targets one known window.
Use raw name-based `CommandClient` helpers only for generic tooling, migration
code, or low-level debugging.

## What gets generated

`client_api_generate_ui(...)` emits three artifacts that must stay aligned:

- one generated header
- one generated source
- one companion `<window>.generated.map`

```mermaid
flowchart LR
    JSON["window/page/reticle JSON"] -->|"client_api_generate_ui(...)"| CPP["generated *_Ui.h / *_Ui.cpp"]
    JSON -->|"same generation step"| MAP["<window>.generated.map"]
    CPP --> CLIENT["typed C++ client"]
    MAP --> RUNTIME["mfd_window runtime"]
    CLIENT -->|"BuildBatch / BuildCommandBatch"| BATCH["generated command batch"]
    BATCH --> RUNTIME
```

Treat those three outputs as one contract:

- the client uses the generated C++ types
- the runtime must load the matching `.generated.map`
- window-to-client feedback identifies pages, strobes, runtime reticles, and
  templates with numeric ids from that generated contract
- if the generated C++ and the map drift apart, generated batches are rejected

The generator validates the Window's optional `apiLevel` before generation.
This release accepts an omitted level or integer `0` as LEVEL 0, and integer `1`
as LEVEL 1 Containers and Widgets; any unsupported or malformed value fails with an explicit
diagnostic. Adding `"apiLevel": 0` to an otherwise identical legacy Window does
not alter the generated header, source, transport IDs, map, or `mappingHash`.
The level is intentionally absent from the generated transport map and hash.
LEVEL 0 requires no extension DLL, additional runtime dependency, or client-code
migration. The shared `ApiLevel` header ships with the existing client API
development component.

For actual LEVEL 1 content, the existing generator loads the Containers Python
extension and emits `mfd::client::Container` handles only for definitions marked
`exposed`. A LEVEL 1 capability selection alone, and non-exposed layout-only
containers, do not change legacy generated names or IDs. See
[API LEVEL 1 containers](./containers.md#generated-c-control).

There is no name-based compatibility path for feedback identity. Regenerate and
ship the generated C++ and map together whenever authored identifiers change.
Only display/business payloads such as capture `label`, `category`, and
`metadata` remain textual.

See [Compatibility between runtime, map, and client](../reference/public_contract.md#compatibility-between-runtime-map-and-client)
for the runtime-side details.

## Generated header shape

The generated root keeps each responsibility explicit instead of mixing
window-level, page-level, reticle-level, and primitive-level controls.

```mermaid
flowchart TD
    UI["<Window>Ui"] --> WINDOW["WindowDisplay via ui.Window()"]
    UI --> PAGE["Page wrappers via ui.PageName()"]
    PAGE --> STROBE["page.strobe : StrobeHandle"]
    PAGE --> STROBE_RET["page.<strobe>Reticle"]
    PAGE --> STATIC["page.<reticle>"]
    PAGE --> DYNAMIC["page.Dynamic<Template>()"]
    STATIC --> PRIMS["typed primitive handles"]
    STROBE_RET --> PRIMS
    DYNAMIC --> DYN_RET["typed dynamic reticle wrappers"]
    DYN_RET --> PRIMS
```

Read that structure as:

- `ui.Window()` controls only the whole-window display surface
- `ui.Page1()` or `ui.Radar()` returns the typed surface for one authored page
- `page.strobe` selects the active strobe, toggles it, and moves it
- `page.defaultReticle`, `page.trackBox`, or similar wrappers expose the reticle
  content of authored static/strobe reticles
- `page.DynamicTrackTemplate()` manages runtime-created dynamic reticles of one
  authored template
- `reticle.SomePrimitive()` returns a typed primitive handle such as
  `TextHandle`, `CircleHandle`, or `LineHandle`

This separation matters:

- `WindowDisplay` is not a reticle wrapper
- page status, page activity, and dynamic sets stay page-scoped
- strobe selection stays on `StrobeHandle`, while strobe reticle primitives stay
  on the generated strobe-reticle wrapper

## Minimal usage

The normal sequence is:

1. load the authored window JSON and its generated map
2. build `CommandClient`
3. construct the generated `*_Ui` root
4. activate the target page
5. stage mutations on typed handles
6. build and send one batch

```cpp
#include "mfd/client/ClientSdk.h"
#include "TutorialUi.h"

mfd::JsonLoader loader;
const mfd::LoadedWindowConfiguration loaded =
    loader.LoadWindowConfiguration("examples/tutorial/assets/windows/mfd_tutorial.json");

mfd::CommandClient client(
    *loaded.window.commandTransports.udp,
    loaded.generatedTransportMap);
if (!client.IsReady())
{
    // Inspect client.LastError() and stop.
}

tutorial_ui::TutorialUi ui;
auto& page1 = ui.Page1();

client.ActivatePage(page1);
ui.Initialize();

page1.page1Ownship.SetVisible(true);
page1.page1Ownship.AircraftLabel().SetText("OWN");
page1.page1Ownship.AircraftLabel().SetBoxed(true);
page1.mfdTutorialCircle.Primitive01().SetRadius(0.18f);

const mfd::CommandBatch batch = ui.BuildCommandBatch(1);
client.SendBatch(batch);
```

The full compiling example remains
[`examples/tutorial/client/src/main.cpp`](https://github.com/benoitfragit/MFDStudio/blob/master/examples/tutorial/client/src/main.cpp).

## Local cycle model

Use the generated root as a small state machine:

| Call | Meaning | Typical use |
| --- | --- | --- |
| `ui.Run()` | starts one new local client cycle and clears dirty flags only; after a refused `ui.SubmitLatest(...)`, `ui.SubmitReset(...)` or `ui.SubmitShutdown(...)` it keeps them until a submission is accepted | normal frame-to-frame loop |
| `ui.Initialize()` | restores the authored baseline and makes the next batch prepend `ResetWindowCommand` | reconnect, restart, full re-sync |
| `ui.BuildBatch()` | emits only currently staged commands | manual send path |
| `ui.BuildResetBatch()` | forces a reset batch first | hard re-sync path |
| `ui.BuildCommandBatch(sequence)` | wraps the generated commands with `mappingHash` and sequence | typical transport submission |
| `ui.SubmitLatest(...)` | builds and submits through `LatestBatchPublisher` | coalesced publisher path |

`ui.SubmitLatest(...)` does not wait for the transport. `LatestBatchPublisher`
keeps at most one frame waiting (worker busy, or a failed send retried with the
next submission) and merges each newer frame into it. A value staged once (a
decoration flag, a text, a color, a brightness, a strobe activation) stays in
the waiting frame until it is delivered or a newer value replaces it: nothing
undelivered is dropped unless the newer frame supersedes it. Merging keeps values
exact: every target ends with the values that the accepted frames, applied one by
one in submission order, give it; only intermediate states may be skipped. Commands
are merged only where the publisher can prove the values are the same, and
everything else keeps its submission order. Two orders are not kept, as before;
both are described below: the creation order of dynamic reticles created in one
waiting frame, and strobe magnet snapping. Merging into a waiting frame is capped
(see "Unsent-batch cap" below): a frame whose merge would exceed the cap is
refused, never merged approximately.

| Command waiting in the publisher | Effect of a newer frame |
| --- | --- |
| static reticle update, container update | merged field by field into the newer update of the same target, the newer value winning; kept when the newer frame has none; only the latest update that addresses no target at all is kept (the runtime refuses a batch holding one, whatever their number) |
| dynamic reticle upsert | same rule, reticle by reticle inside bulk upserts, between upserts of one instance only; dropped when the newer frame upserts the reticle from a provably different template (another name, or another generated id); when the newer frame first removes the reticle, only an upsert that hides it stays, so that removal finds an instance |
| dynamic reticle removal | kept, ahead of the newer frame: a removal followed by an upsert is sent as the removal then the upsert; replaced by the newer removal when the newer frame first removes the instance created after it |
| dynamic set visibility, strobe magnet | the latest command of each spelling of a set is kept, in the order of those latest commands; replaced by what the newer frame does to the same spelling of the set |
| window display update | merged field by field, the newer value winning |
| strobe update | merged per strobe: an update that selects a strobe is merged into the entry of that strobe, which moves after the other strobes of the page so that the strobe selected last stays current; an update that selects none is merged into the strobe selected last, or into one leading entry for the strobe current before the waiting frame. When pages, or the strobes of a page, are spelled two ways (by name and by generated id), the updates of that page stay in order and only an update of the same target as the one just before it is merged |
| page activation | replaced by a newer activation |
| page view | a complete state: the latest view of each page spelling is kept, in the order of those latest views, and replaced by a newer view of the same spelling |
| widget command | kept, in order |
| reset | sent first; it voids the waiting commands that precede it and keeps those submitted after it |

Three boundaries apply. A reset in the newer frame, or a different mapping hash,
replaces the waiting frame entirely. Name-addressed and id-addressed writes that
may target the same primitive, page or strobe are not merged: they are sent in
their original order. A template named in one upsert and identified by generated id
only in the next is treated as the same template: within one instance lifecycle the
runtime refuses another template anyway. Page and template names are compared
without letter case. A removal is a
lifecycle barrier: when frames are merged, a removal followed by an upsert of the
same dynamic reticle is sent as the removal then the upsert, so the runtime
recreates the reticle from its template, from the same template or from another
one, and the deltas of the removed instance are dropped. One removal per reticle is
kept at most: remove, recreate, remove and recreate reduce to one removal and the
last recreation, and each reticle ends in the state that the frames applied one by
one give it. When a merged
frame exceeds the 512-unit limit described below, the
removal and the recreation can fall in two consecutive batches; an upsert kept only
so that a removal finds its reticle hides it, so no batch shows a removed reticle.

Dynamic reticle commands are merged when they use the same addressing: the same
page name or page id, the same reticle name or runtime id, names compared without
letter case and surrounding spaces, as the runtime compares them. Two different
addressings are told apart only when every path a batch may take resolves them to
two reticles: in process (`CommandProcessor` resolves the page by id or by name and
the reticle by name, else by its runtime id), over the wire through a
`CommandClient` with a transport map (it sends the page id and the runtime id, else
one it derives from the page name and the reticle name), and through a
`CommandClient` without transport map, the one `LatestBatchPublisher(config)` and
the generated UDP transport use: it resolves a page by its generated id alone,
never checks the page name, refuses a page without id, and derives the runtime id
of a named reticle from the page name as the command spells it, empty for a page
given by id only. The publisher derives these runtime ids the same way. A page
given by generated id only gets its name, for the mapped client, from another
command of the waiting frames that carries both.

The publisher has no transport map, so some addressings stay unprovable: the same
reticle name on a page named in one command and identified by generated id only in
another, a name without page name against a runtime id, or a name with a runtime id
against the same name without it. Two addressings that one path resolves to one
reticle are one reticle too, even when they look alike: two names with one runtime
id on one page are one reticle over the wire, one name with two runtime ids is one
reticle in process, two page names with one page id are one page without
transport map, and two names whose derived runtime ids collide are one reticle
over the wire. A name on a page given by generated id only, when no command of
the waiting frames gives that page's name, is compared under each page name the
waiting frames give without page id, since the transport map may give its page
that name. Two limits follow. Two such names colliding under a page name that no
command gives are not detected: the publisher does not have the map, and such
names need a crafted 63-bit collision. And the comparisons are bounded by
64 n + 4096 for n reticles in the waiting frames (a window's pages named in the
frames times the names on pages given by id only stays far below); past that
bound, all those reticles keep their submission order and the waiting frame grows
until the cap. Commands of such a group keep their submission order, without
merging across one another, however many changes of addressing the waiting frames
hold; a primitive written by name in one upsert and by generated id in the next is
handled the same way. Static reticles and containers follow the same rule: a
target addressed by name and a target addressed by generated id (or one page
spelled by name and by id) may be one, so their updates keep their order. Such
frames are never merged approximately; they make the waiting frame grow, and the
cap bounds it. The generated UI always uses one full addressing per target and
stays far below the cap; a reticle recreated under its name with a new runtime id
keeps the order of its commands across the removal.

The analysis of addressings runs at each merge of a frame into the waiting frame,
under the publisher lock, from the cheapest exact proof to the full analysis:

- when every reticle has one addressing shape, page and runtime id without name,
  and not both a page name and a page id, different addressings are always
  different reticles: nothing is computed;
- when every reticle gives a page id and a runtime id (the generated UI), or a
  page name and a name only, the addressings are hashed in place, without building
  a string; unless two different ones share a page id and a runtime id or a name,
  or a derived runtime id, each reticle is alone;
- otherwise, or at the first doubt (a shared value, a hash collision, a crafted set
  of values), the full analysis sorts the identities of the addressed reticles. Its
  cost grows as n log n with their number n, whatever the mix, where it was
  quadratic in the reticles sharing one name or runtime id.

Measured on a Linux test machine (optimized build), one submission with 50
reticles waiting costs about the same as before the analysis existed: 56 µs
instead of 55 µs for the generated UI, 52 µs for names and 46 µs for runtime ids
(unchanged), and 68 µs instead of 112 µs for the generated UI with one reticle
named on a page given by id only. The full analysis of 4096 reticles that share
one runtime id on 4096 pages takes about 1.5 ms instead of 54 ms. These figures
come from `client_api_publisher_benchmark` and `client_api_identity_benchmark`,
run with `ctest -L benchmark` (they are excluded from the CI presets) or directly;
build in Release to compare.

Two orders are not kept, as before. Dynamic reticles created in one waiting frame
may be created in another order: when one of them is updated again by a newer
frame, its creation is sent with that newer upsert, after reticles created later.
The runtime draws the reticles of one template in creation order, so two reticles
of one template that overlap may be drawn in the other order; their values are
exact. And strobe updates are sent after the dynamic reticle commands of the waiting
frame, while a strobe with a magnet snaps to the dynamic reticle nearest at the
moment its position is applied. A client that moves a magnet strobe and dynamic
reticles in the frames of one outage may see the strobe snap to a reticle position
of a later frame.

### Unsent-batch cap

The cap is `LatestBatchPublisher::kMaxUnsentWorkUnits` = 16384 work units (one per
command, one per entry of a bulk dynamic upsert). It bounds how far merging can grow
the waiting frame, and so the cost of one merge. It equals the reticle budget of one
runtime document and four bulk upserts of 4096 dynamic reticles, but it is not a
bound on what a client can address: dynamic reticles, containers, widgets and page
views come on top of that budget.

- A frame submitted when nothing is unsent (no waiting frame, no send in progress)
  is always accepted, whatever its size, and sent as consecutive batches of at most
  512 units, as before the cap existed.
- A frame merged into a waiting frame, or submitted while a part is being sent, is
  accepted only when the merge, the part being sent included, stays within the cap,
  and within the 4096 widget commands of the widget limit (below). A frame that the
  waiting frame absorbs exactly, or that replaces it (a reset, or another mapping
  hash) and fits, is accepted at the cap.
- So what is unsent never exceeds the larger of the cap and the largest frame
  accepted while nothing was unsent, plus the frames built by `BatchBuilder`
  submissions that a limit refused, kept together as described next. Once one is
  kept, only builders already running can add theirs, so they are bounded by the
  number of concurrent builders.

A frame refused by `SubmitLatest(CommandBatch)` (or the command-vector overload)
returns `false`, `LastError()` reports "Unsent batch is full", nothing of the frame is
kept, and the waiting frame is left as it was. The caller still owns the frame:
submitting it again is accepted once nothing is unsent: once the waiting frame and
any kept frame are delivered, and no other submission has been accepted meanwhile.
A newer frame can be submitted instead.

`SubmitLatest(BatchBuilder)`, which `ui.SubmitLatest(...)`, `ui.SubmitReset(...)` and
`ui.SubmitShutdown(...)` use, never loses what its callback built. Building commits the
client's "last sent" state (the dirty flags of the generated handles), so a built
frame that a limit would refuse is kept whole behind the waiting frame, and sent as
soon as the waiting frame is delivered. While it waits, every submission is refused,
through the builder overload before its callback runs: the client's staged changes
stay staged, and the next accepted `ui.SubmitLatest(...)` sends them. The generated
UI records the refusal: until a submission is accepted, `ui.Run()` keeps the dirty
flags it would clear, so a change staged in a refused frame (the window display,
a static reticle, a strobe, a dynamic reticle, a widget or a container) is not
dropped by the next cycle. Nothing
overtakes the kept frame. A client that drives handles without the generated
`Run()` must not clear their dirty flags after a refused submission either.

A frame above the 512 work units that the runtime applies atomically is sent as
consecutive batches of at most 512 units, in command order, with the same
sequence and mapping hash. The generated UI does not route page activation or
page view through `ui.SubmitLatest(...)`: `SendStartup` sends them synchronously
through `CommandClient` and reports a failure to the caller.

`CommandClient` assigns every transmitted batch a non-zero numeric
client/session/batch identity. A batch fitting in one datagram is encoded as
chunk `0/1`; a larger atomic batch keeps the same identity across all chunks.
The client and session identities remain stable for the lifetime of the
`CommandClient`, so sequence filtering stays isolated from other clients using
the same generated mapping. Construct a new client for a restarted transport
session. Sequenced generated batches sent without this scope are rejected by
the runtime.

Incomplete fragmented batches are held only within strict aggregate wire,
estimated-memory, command-count, and chunk-slot budgets. The runtime expires
inactive reassemblies after five seconds even when no new datagram arrives, and
a successful window load or reload clears all fragment and sequence history.
Repeated copies of an already received chunk do not extend its lifetime.

One atomic batch is capped at 512 work units. A bulk dynamic-reticle command
uses one unit per reticle; every other command uses one unit. `CommandClient`
rejects a larger logical batch before sending its first datagram, and the
runtime independently rejects oversized or forged batches. Contiguous fragments
of the same multi-chunk batch can be processed in one frame within the existing
batch-count and work limits. The group remains a frame barrier, so completing a
reassembly cannot combine unrelated work or bypass the per-frame work ceiling.

## Coordinates and units

The generated client API uses the same logical coordinate system as the authored
JSON. It never switches to pixels.

```text
          y = +1
            ^
            |
 x = -1 <---+---> x = +1
            |
            v
          y = -1
```

Rules to keep in mind:

- `(0, 0)` is the page center
- `x > 0` goes right
- `y > 0` goes up
- authored and generated coordinates use the same normalized `[-1, 1]` frame
- window pixel size changes do not change these logical coordinates

This applies directly to:

- `Reticle::SetPosition(...)`
- `DynamicReticle::SetPosition(...)`
- `PrimitiveHandle::SetPosition(...)`
- `StrobeHandle::SetPosition(...)`
- primitive-local geometry such as line endpoints, radii, widths, heights, and
  point lists

Examples:

- `mfd::Vec2 {0.0f, 0.0f}` is the page center
- `mfd::Vec2 {0.5f, 0.0f}` is halfway to the right edge
- `mfd::Vec2 {0.0f, -0.7f}` sits below the center
- `0.18f` for a circle radius is a logical size, not `18 px`

If your client already works in nautical miles, radians, or another domain
frame, convert on the client side before sending generated commands. The page
space itself still remains the same normalized authoring space described in
[Concepts](../concepts.md) and [JSON Syntax](../reference/json.md).

## Surface guide

| Surface | What it owns | What it does not own |
| --- | --- | --- |
| `ui.Window()` | inversion, brightness, disabled state | pages, reticles, primitives |
| `ui.PageName()` | page activity view, page status, page strobes, dynamic sets | whole-window display |
| generated reticle wrapper | one authored static reticle | strobe selection, page status |
| generated strobe-reticle wrapper | the reticle content of one strobe variant | strobe activation and selection |
| `page.strobe` | active strobe selection, active flag, position | strobe reticle primitive geometry |
| generated dynamic set | create/remove runtime instances of one template | authored static reticles |
| typed primitive handle | one exposed primitive | page activation or window display |

## Getter behavior

Generated `Get*` accessors are read-only views over the effective value. They
resolve in this order:

1. the latest staged `Set*()` override
2. the authored JSON value, when present
3. the C++ model default

Important consequences:

- calling a getter never stages a command
- calling a getter never mutates the next batch
- `GetValue()` on generated status wrappers is the counterpart of `SetValue()`
- `GetText()` on a reticle wrapper reads the reticle-level text field, not the
  status primitive

Allocation behavior stays explicit:

- text getters return `std::string_view`
- an exposed `text` primitive (`TextHandle`) offers `SetBoxed`, `SetCrossed`,
  `SetUnderlined` and `SetStruckThrough`. Each setter sends only its own flag:
  the other decorations keep their authored or last published value. On the
  `ui.SubmitLatest(...)` path a flag sent once is kept while its frame waits in
  `LatestBatchPublisher`, for static and dynamic reticles alike (see
  [Local cycle model](#local-cycle-model))
- point-list getters return `const std::vector<mfd::Vec2>&`
- copy into an owning container only if you must keep the value after a later
  mutating call on the same handle

Window-level and page-level getters remain intentionally narrow. In particular,
`WindowDisplay` stays a dedicated surface exposed through `ui.Window()` instead
of being folded into reticle wrappers.

## Linking

Generated code and shipped examples link only `mfd_client_api`, even when they
reach helpers such as `CommandClient`, `JsonLoader`, or
`LatestBatchPublisher` through the packaged SDK surface.

External CMake consumers use:

```cmake
find_package(MFDStudioClientApi REQUIRED)
target_link_libraries(my_client PRIVATE MFDStudio::ClientApi)
```

The two umbrella headers are:

- `mfd/client/ClientSdk.h` for standalone applications and shipped examples
- `mfd/client/GeneratedUiSupport.h` for generated source files

## C++ API reference

The GitHub Pages site is split in two parts:

- this `mdBook` handbook page for workflow and usage guidance
- the generated Doxygen reference under [API Reference](../api.md) for exact
  signatures

For the exact signatures of `CommandClient`, `LatestBatchPublisher`,
`WindowLivenessMonitor`, and the client SDK helpers, see the
[C++ API Reference](../api.md).

## Preset and custom colors

Static and dynamic reticles and their exposed primitives accept `SetColor(mfd::ColorPreset::Green)` alongside the existing RGBA overload. Fill-capable primitives also accept `SetFillColor(mfd::ColorPreset::Yellow)`. See the [color reference](../reference/colors.md) for the palette, working C++ example, batching and wire compatibility.

### Publisher shutdown ownership

`LatestBatchPublisher::Stop()` is idempotent and accepts concurrent callers while
the publisher is alive. A send/error callback may request stop: it drops pending
work and returns without joining itself. An external `Stop()` or the destructor
then joins the worker; external callers serialize finalization. Failed sends
are never requeued after stop. Callbacks must finish for external shutdown to
complete.

Destroy the publisher outside its callbacks, after all other API callers have
finished. Destruction from a worker callback is a lifetime-contract violation
and terminates the process rather than detaching a worker using freed state.
`Flush()` must also be called outside send/error callbacks.

### Publisher failures and `Flush()`

`Flush()` waits for send attempts, not for delivery: it returns once no send is in
progress and no batch is ready to be sent. A failed send keeps its undelivered batch
and merges it with any batch accepted in the meantime, following the same coalescing
rules as when the worker is busy. What happens next depends on whether a
`SubmitLatest(...)` call was accepted while the failed send was in flight:

- yes: the merged batch is sent again at once, and `Flush()` waits for that attempt;
- no: the batch is retained without retry until the next submission, so a
  persistent transport failure costs at most one send attempt per submission,
  never a busy loop. `Flush()` returns and `LastError()` reports the failure.

The next submission may be refused, which `SubmitLatest(...)` reports with `false`.
This happens when the pending batch has accumulated widget commands during an outage
and the new batch would exceed the 4096 widget commands queued or in flight
("Widget confirmation queue is full"), when the merge would exceed the unsent-batch
cap ("Unsent batch is full"), or while a frame built by a `BatchBuilder` is kept. All
refusals follow the same rules, and a frame kept for a builder counts as an accepted
submission. A frame submitted when nothing is unsent is never refused by either
limit. The refusal still triggers one retry of the retained batch. Like any pending batch above 512 work units, it is sent as consecutive
batches of at most 512 units (one widget command is one unit), and `Flush()` waits for
all of them. So once the transport has recovered, that single retry empties the queue,
in submission order, and submitting the refused batch again is accepted. If one of
those sends fails, what is left is retained as described above: under a persistent
failure each refusal costs exactly one send attempt. A refusal made while the queue is
still being sent changes nothing: the remaining batches are sent anyway.
While a retry is still in flight its widget commands and work units count as queued,
so an immediate resubmission is refused again and does not start another retry.

A `SubmitLatest(...)` call made from a send or error callback runs on the worker
thread, inside the failed send. Its batch is merged and kept, but it does not count as
accepted during the send: after a failure it waits, with the failed batch, for the next
submission made outside the callbacks. A callback that submits on every failure
therefore cannot start a retry loop, and `Flush()` still returns.

After `Stop()`, a failed batch is dropped and never retried.

## Widget handles and feedback

[LEVEL 1 widgets](./widgets.md) use the existing generator and command channel.
Exposed instances generate Page-scoped `Widget`, `CheckedWidget` or
`NumericWidget` handles; every instance has a numeric event route, including
private instances. `RuntimeFeedbackState::TakeWidgetEvents()` yields typed
requests. Confirm with the appropriate setter and `Acknowledge(requestId)`;
acknowledge alone to reject. Setters represent outgoing intent, not remote state
getters. Generate and ship the C++, map and referenced widget assets together.
