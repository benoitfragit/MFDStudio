# LHLD

The LHLD example is a standalone asset/client pair under `examples/lhld`.
It renders one tactical Multi-Function Display with a working format menu:
**FCR** (air-to-air scope and ground map), **SMS** (weapon, inventory, selective
jettison and air-to-ground delivery), **HSD** with its control page, **TGP**,
**WPN**, **TEST** and **DTE**. The page set is a self-contained demonstration
driven by a deterministic fake airspace. The drawings are original; they follow
the general behavior of an F-16 style display and are not a training reference.

![Demo sequence rendered by the MFDStudio runtime](../images/lhld/lhld-demo.gif)

- Assets: `examples/lhld/assets`
- Client: `examples/lhld/client`
- Runtime window: `examples/lhld/assets/windows/lhld_window.json`
- Client target: `lhld_client`
- Visual references: `examples/lhld/visual_ref`

The MFD pages use the bundled `ShareTechMono-Regular.ttf` font under the SIL
Open Font License 1.1. The `.ttf` and `OFL-ShareTechMono.txt` files live under
`examples/lhld/assets/fonts` and are staged with the runtime assets. Text
primitives define explicit letter spacing to avoid the overly tight raylib
default-font look.

Unlike the HUD, which drives a separate `mfd_window` process over UDP, the
MFD client **hosts the runtime in-process**: it embeds `mfd_runtime_api`
(`RuntimeSession` + `OffscreenSurface`), renders the active page offscreen, and
composites the resulting image into a DX11 texture drawn at the center of a
20-button MFD bezel painted with Dear ImGui. The generated UI still publishes
command batches over loopback UDP, so the integration boundary is identical to
every other MFD client.

Build the client (Win32 only):

```powershell
cmake --build --preset debug-win32 --target lhld_client
```

Run it from the repo or staged build tree:

```powershell
.\Scripts\Start-LHLD.bat
```

No separate runtime window is launched - the MFD screen is rendered offscreen
inside the client and shown in the bezel.

## Layering

The client mirrors the HUD layering so an external avionics producer can
replace the mini-simulation while keeping the projection, controller and
generated UI:

- `MfdTypes.h` - semantic sample (`MfdInputSample`) plus projected page frames.
- `MfdInputSource.h` - replaceable semantic producer contract. A real simulator
  can implement this interface and inject it into `MfdApplication` without
  changing the generated UI or page assets.
- `MfdProjection.h/.cpp` - stateless projection: airspace to FCR B-scope, and
  polar navigation to the heading-up HSD compass rose, including visible route
  legs between consecutive steerpoints.
- `MfdRadarGeometry.h/.cpp` - shared semantic radar geometry. The simulation
  uses it to decide track publication; the projection uses it to map already
  published measurements without owning track visibility.
- `MfdRadarControls.h/.cpp` - documented FCR range detents and scan-pattern
  resolution shared by the panel, simulation and controller.
- `MfdRadarSimulation.h/.cpp` - deterministic fake airspace/radar producer. It
  owns track motion, closure/aspect derivation, visibility and the animated
  azimuth sweep. Operator intent is pushed in from the panel; the source
  publishes validated effective radar state, including the mandatory NORM
  return on STT entry.
- `MfdFormatManager.h/.cpp` - formats behind OSB 12, 13 and 14, the format
  menu, SWAP, and the page that presents a format in each master mode.
- `MfdLegends.h/.cpp` - text and selection state of every OSB legend.
- `MfdAvionicsControls.h/.cpp` - pure button actions of the added pages.
- `MfdAvionicsProjection.h/.cpp` - datalink, threat, launch-zone, ground-map and
  line-of-sight projections.
- `MfdAvionicsSimulation.h/.cpp` - demo producer of the same data.
- `MfdFcrOverlay.h/.cpp` - reticles added on top of the FCR page.
- `MfdSensorPages.h/.cpp` - adapter of the HSD layers and added pages.
- `MfdController.h/.cpp` - generated-UI adapter that writes the pages every
  frame, owns text formatting and lazily retains capturable dynamic-track
  handles. It owns no simulated radar state.
- `OffscreenMfdView` / `Dx11TextureUploader` - host the runtime offscreen and
  upload its RGBA8 frame into a DX11 texture. They are split into separate
  translation units so raylib and `windows.h`/Direct3D headers never mix.
- `MfdApplication.h/.cpp` - the ImGui bezel, MFD image and operator controls.
- `CockpitUi.h/.cpp` - the cockpit-only visual primitives, responsive console
  layout, annunciators, tactile buttons and two-position switches.

## Control is separate from the simulation

Exactly like the HUD, the control surface (the 20 OSB bezel and the
context-sensitive cockpit console) only collects operator intent into
`RadarSettings`, `StoresState`, the shared `MasterMode` and the navigation
selection. That intent is pushed into the simulation once per frame; the
simulation owns physics and airspace state. The bezel buttons carry no
business logic beyond selecting the page or toggling a control.

## Demo tour

Every picture below was rendered by the MFDStudio runtime from the shipped
assets and the generated client. Start the client with `Start-LHLD.bat` and
follow the steps to reproduce them.

### Choosing a format

![Format menu](../images/lhld/lhld-menu.png)

1. Press **OSB 14**, whose `FCR` mnemonic is highlighted. The menu opens.
2. Press the button next to a format, for example **OSB 19** for `TGP`. It is
   assigned to OSB 14 and displayed.
3. Press **OSB 13** or **OSB 12** to show the formats behind those buttons.
4. Press **OSB 15** (`SWAP`) to exchange the three formats with those of the
   opposite MFD.

A format sits behind one button at most: choosing one that another button
already had leaves that other button blank. Each master mode remembers its own
three formats.

### Fire-control radar

![RWS, TWS, STT, air combat, expanded and ground-map radar](../images/lhld/lhld-demo-fcr.png)

From left to right and top to bottom:

| Scene | How to reach it |
| --- | --- |
| Range while search | Default FCR format |
| Track while scan | OSB 2 |
| Single-target track | Place the cursor on a track, then **BUG** and **STT** on the panel |
| Air combat | OSB 1; OSB 2 steps the scan pattern |
| 4:1 expansion | OSB 3 |
| Ground map | Select the **A-G** master mode |

Symbols drawn over the radar picture:

- white filled squares are search returns, hollow yellow squares are track
  files, and a circled filled square is the bugged target. A radar track turns
  red and flashes while its position is extrapolated;
- a circled hollow square is an STT target and a circled triangle an air-combat
  target;
- circles, squares and triangles in green, cyan, yellow and red are friendly,
  wingman, unknown and hostile datalink tracks. They are filled when ownship
  radar tracks the same aircraft. An unknown datalink track and a track file are
  both hollow yellow squares; a datalink track keeps its color in every mode.
  Under the cursor, a radar track hides the datalink symbol next to it so that
  it cannot take the capture used by **BUG**;
- the vertical column on the right is the launch zone of the bugged target. The
  caret is the target range and the box is the no-escape zone.

### Horizontal situation display

![Centered and depressed HSD, and its control page](../images/lhld/lhld-demo-hsd.png)

OSB 1 toggles the centered and depressed presentations, OSB 19 and 20 change
the range, and OSB 5 opens the control page. The cyan sector is the FCR scan
volume at the scale of the HSD. Boxed options on the control page are the
displayed layers: `FCR` scan volume, `PRE` threat rings, `NAV1` route, `ADLNK`
datalink and `RINGS`.

### Stores

![Missile, inventory and selective-jettison pages](../images/lhld/lhld-demo-sms.png)

The SMS format opens on the weapon of the master mode, or on the inventory in
NAV. OSB 4 shows the inventory and OSB 11 selective jettison; the same button
returns to the weapon.
In A-G the format shows the delivery profile:

![Air-to-ground delivery](../images/lhld/lhld-air-to-ground.png)

### Sensors and sensor of interest

![Targeting pod, weapon video and a silent radar](../images/lhld/lhld-demo-sensors.png)

- **TGP:** OSB 1 leaves standby, OSB 3 changes the field of view and the panel
  selects the track mode. The `L` cue flashes while the laser fires.
- **WPN:** power the weapon with OSB 1 or **WPN PWR** and wait for the seeker. The cross flashes
  until the line of sight allows a launch.
- **SOI:** the panel button moves the sensor of interest. The border marks the
  page that owns it, and `NOT SOI` marks a sensor page that does not.

## Pages

| Page | Format | Shown when |
| --- | --- | --- |
| `Radar` | FCR | NAV, A-A and DGFT master modes |
| `GroundMap` | FCR | A-G master mode |
| `Sms` | SMS | Missiles, inventory and selective jettison |
| `Ag` | SMS | A-G weapon |
| `Nav`, `NavControl` | HSD | Display and its control page |
| `Tgp`, `Wpn`, `Test`, `Dte`, `Blank` | Same name | Always |
| `Menu` | - | The displayed format button is pressed again |

`TEST` and `DTE` only present their legends; the demo has no built-in test or
data cartridge behind them. On the FCR, `CNTL` and `ASGN` are legends without an
action. The A-G page displays the ripple count and pairing, but the demo
releases one store at a time.

## Interaction

- The host opens as a wide left-avionics console: the MFD sits in its bezel on
  the left and the page-specific controls in a panel on the right. The console
  stacks below the MFD when the window is narrowed.
- The top selector shows any format directly, and keyboard **1 / 2 / 3 / 4** the
  FCR, SMS, HSD and TGP.
- On the **FCR**, OSB 4 silences the radar, OSB 16 steps the IFF mode, OSB 17 cycles the bar scan, OSB 18 the azimuth width, and OSB
  19/20 the 5/10/20/40/80/160 NM range rotary without wrapping. Entering TWS
  initializes A2/3B; its coupled patterns are A6/2B, A2/3B and A1/4B. The panel
  **ANT ELEV** thumbwheel moves the search volume. **FCR PWR** OFF displays
  `FCR OFF`; power ON with **RF** OFF displays `NO RAD`.
- On the **SMS** weapon page, OSB 6 steps the missiles and OSB 10/16 select a
  station of the right or left wing. On selective jettison, OSB 6 steps the
  station and the panel **JETTISON SELECTED** releases it. **EMERGENCY JETTISON**
  clears the whole inventory.
- On the **A-G** page, OSB 2 toggles CCIP/CCRP, OSB 6 steps the loaded
  stations, OSB 7 the profile, OSB 8 single/pair, OSB 9 the interval and OSB 10
  the ripple count. The panel **PICKLE** releases: MASTER ARM removes the store,
  SIM only runs the timer.
- On the **ground map**, OSB 7 freezes the returns while the radar transmits, OSB 9 recenters the cursor and
  OSB 19/20 change the range.
- On the **HSD**, OSB 7 steps the steerpoint, OSB 8 inserts the draft waypoint
  and OSB 11 removes the route legs and bullseye.
- Click the FCR screen, or drag **CURSOR SLEW**, to move the acquisition cursor.
  **BUG** designates exactly the track captured by the runtime strobe; no
  nearest-track calculation is used. Four tracks start around the cursor so their
  EXP separation is visible at once.

## Driving the overlay from another simulation

`MfdInputSample` gained two members, both optional. A source that ignores them
keeps the previous FCR picture: no SOI cue, no datalink, no launch zone.

```cpp
lhld::MfdInputSample sample = ...;

lhld::DatalinkTrack& wingman = sample.avionics.datalink[0];
wingman.active = true;
wingman.identity = lhld::DatalinkIdentity::Wingman;
wingman.bearingDeg = 330.0f;
wingman.rangeNm = 14.0f;
wingman.altitudeFt = 24000.0f;
wingman.flightNumber = 2;

sample.avionics.launchZone = {true, 2.0f, 6.0f, 14.0f, 22.0f};
sample.avionics.controls.sensorOfInterest = lhld::SensorOfInterest::ThisDisplay;
```

`MfdInputSource::ApplyAvionicsControls()` delivers the operator controls of the
added pages. It has an empty default implementation, so an existing source
compiles unchanged. The client reads the controls back from the published
sample: a source that ignores them keeps the search radar and default pages.

`MfdFormatManager` owns menu and page selection:

```cpp
if (formats.PressOsb(osb))
{
    lhld::ResetSecondaryViews(controls);
}
else
{
    lhld::ApplyAvionicsOsb(controls, page, osb);
}
page = lhld::ResolveMfdPage(formats.Selection(), masterMode, controls);
session.SetActivePage(lhld::MfdPageName(page));
sample.formats = formats.Selection();
```

## FCR integration API

An external radar publishes one `RadarTrack` per sensor track using slant range
in nautical miles and azimuth/elevation in degrees. It does not publish target
altitude or authored B-scope coordinates. The stateless projection derives
altitude and display placement from ownship state and current radar settings.
The UI cursor remains a two-axis `[-1, 1]` input; conversion to azimuth, display
range and cursor altitude limits remains inside the projection/controller
boundary.

The bugged track is commanded and reported separately. `BugTrack(index)` and
`UnbugTrack()` are requests, sent once per press. The radar accepts or refuses
them, and publishes the result as the `SystemTarget` or `SingleTargetTrack`
state of one track; the display never marks a track as bugged by itself.
`FindDesignatedTrack(sample.tracks)` returns its slot. A real radar maps these
two calls to its own designation command, and keeps each track in the same slot
while it exists:

```cpp
void RealAircraftMfdSource::BugTrack(const int trackIndex) noexcept
{
    // Ask the radar; its next report sets RadarTrack::state.
    radarLink_.RequestDesignation(trackIndex);
}
```

`RadarSettings::selectedAzimuthScan` and `selectedScanBars` carry operator
intent. The input source resolves them and publishes `azimuthScanWidthDeg`,
`scanBars` and `scanCenterAzimuthDeg` as effective radar state. The controller
only formats these published values. Narrow search volumes are centered on the
ACQ cursor and affect track publication in the simulation; all tracks and the
cursor remain projected against the fixed -60/+60-degree FCR video.

`RadarSettings::fieldOfView` is the semantic NORM/EXP command and effective
state. EXP is valid in RWS, a bugged RWS presentation, and TWS. The radar source
decides which expanded targets remain published; projection applies exactly
4:1 about the cursor but never changes `RadarTrack::active`. The cursor and
antenna scan stay referenced to the unexpanded display, and STT always publishes
NORM. A real radar source must also suppress target-driven bump azimuth and auto
range changes while EXP is active; those automatic functions are absent from
the bundled simulation.

The panel and bundled simulation are demonstrators only. A real simulator should
replace `MfdInputSource` and publish `MfdInputSample` directly; generated page
handles, OSB reticles and runtime transport details do not need to leak into the
external integration.

Visual reference captures used for the MFD page work are kept in
`examples/lhld/visual_ref`. The folder preserves the SMS A-G, SMS S-J, HSD and
planform crops used to audit proportions and visual density. Reference files
are documentation-only and must not be added to the runtime asset graph.
