# HUD

The HUD example is split into a reusable shared library and a main client
under `examples/hud`.

- Assets: `examples/hud/assets`
- Reusable HUD runtime (DLL/shared library): `examples/hud/runtime`, target
  `hud_runtime`
- Main HUD client (executable): `examples/hud/main`, target `hud_client`
- Scene publisher without a panel (executable): `examples/hud/showcase`, target
  `hud_showcase`
- Runtime window: `examples/hud/assets/windows/hud_window.json`
- Tests: `hud_client_tests` (white-box) and `hud_runtime_client_tests`
  (linked against the hud_runtime shared library)

![Live HUD window, navigation scene](../images/hud/hud-display.png)

`hud_runtime` contains everything an external aeronautical simulation needs to
publish HUD frames from a `hud::HudInputSample`: the semantic input contract,
the projection and symbology geometry (including the EEGS funnel), the
generated `HudUi` wrapper, the transport lifecycle and the runtime assets/font
staging. It never links ImGui, d3d11 or dxgi and never includes
`HudApplication`, `HudSimulation`, `SimulationControls`, `PilotControls`,
`EnvironmentControls`, `HudAircraftDynamics`, `HudPhysics` or
`Win32Dx11ImGuiHost`.

`hud_client` is the interactive Win32/DX11 ImGui client. It owns the operator
panel, the mini-simulation with its client-local six-degree-of-freedom
`HudAircraftDynamics`, pure environment helpers (`HudPhysics`) and sample
armament constants. It consumes `hud_runtime` exactly like an external
integration would. `hud_runtime.dll` is copied next to `hud_client` by the
build.

The client data flow keeps the `hud_main` / `hud_runtime` boundary explicit:

```
ImGui controls
  ├── PilotControls
  └── EnvironmentControls
          |
          v
  SimulationControls
          |
          v
  hud_main::HudSimulation
          |
          v
  hud::HudInputSample
          |
          v
  hud_runtime
          |
          v
  generated HUD window
```

The HUD window uses the bundled `ShareTechMono-Regular.ttf` font under the SIL
Open Font License 1.1. The `.ttf` and `OFL-ShareTechMono.txt` files live under
`examples/hud/assets/fonts` and are staged with the HUD assets. Text primitives
also define explicit letter spacing so the HUD does not fall back to raylib's
default font metrics.

Build the runtime window, the HUD library and the client:

```powershell
cmake --build --preset debug-win32 --target mfd_window hud_runtime hud_client hud_showcase hud_client_tests hud_runtime_client_tests
```

Launch the runtime window:

```powershell
.\Scripts\Start-HUD.bat
```

Then start the client:

```powershell
.\build\vs2022-win32\examples\hud\main\Debug\hud_client.exe
```

The runtime client resolves `assets/windows/hud_window.json` from the staged
layout next to its working directory first, then falls back to the
in-repository asset path, and drives the generated transport map next to the
authored window JSON. `mfd_stage_hud_runtime_assets()` copies the HUD asset
tree (window JSON, generated map, pages, reticles and the HUD font) next to
any consumer executable, and the `_Exec` staging also receives
`hud_runtime.dll` through the runtime-DLL copy step.

## Showcase

`hud_showcase` publishes one named scene to the HUD window. Each scene presets
the controls of the bundled mini-simulation; it contains no HUD coordinate, so
the same picture can be approached by hand from the `hud_client` panel. The
`landing` scene is the exception: its stick command lies inside the dead zone of
the panel. Without
`--animate`, the simulation stops at the documented instant and the picture does
not change.

![Tour of the eight HUD scenes](../images/hud/hud-demo.gif)

The tour plays the eight scenes in turn: navigation, climbing right turn,
missile, gun without a lock, gun in a turn, CCIP, strafe and ILS approach. Watch
the horizon tilt in the turns, the bank pointer leave its scale beyond 45
degrees, and the gun funnel bend with the aircraft.

### Reproduce a scene

Start the HUD window first, then the publisher:

```powershell
.\Scripts\Start-HUD.bat
.\build\vs2022-win32\examples\hud\showcase\Debug\hud_showcase.exe --scene landing
```

| Option | Effect |
|---|---|
| `--list` | Prints the scene names |
| `--scene NAME` | Selects the scene; `nav` by default |
| `--animate` | Runs the simulation in real time from its reset state |
| `--assets DIRECTORY` | Uses this asset directory instead of the staged one |

The tool stops when the HUD window closes or when it is interrupted. It prints
the reason and returns 0: the client reports a closed window and a lost
transport the same way. An unknown scene or option returns 2, a failed
initialization returns 1.

The equivalent settings in the `hud_client` panel, starting from a reset:

| Scene | Panel settings | Simulated time |
|---|---|---|
| `nav` | Mode NAV | 3 s |
| `turn` | Mode NAV, stick at 25 % right and 15 % nose-up | 1.5 s |
| `landing` | Mode LDG, gear down, landing mode, ILS powered, selected and valid, command steering, throttle at idle, stick at 0.2 % nose-up, terrain at 4560 m | 104 s |
| `missile` | Mode A-A, missile | 3 s |
| `eegs` | Mode A-A, gun with EEGS, no lock | 3 s |
| `eegs-turn` | Mode A-A, gun with EEGS, no lock, stick at 25 % right and 30 % nose-up | 1.5 s |
| `ccip` | Mode A-G, CCIP | 3 s |
| `strafe` | Mode A-G, STRF | 3 s |

### Scenes

The navigation scene is the picture at the top of this page.

| Climbing right turn (`turn`) | ILS approach (`landing`) |
|---|---|
| ![Climbing right turn](../images/hud/hud-scene-turn.png) | ![ILS approach](../images/hud/hud-scene-landing.png) |

| Missile (`missile`) | Gun (`eegs`) |
|---|---|
| ![Missile presentation](../images/hud/hud-scene-missile.png) | ![Gun presentation](../images/hud/hud-scene-eegs.png) |

![Gun presentation in a turn](../images/hud/hud-scene-eegs-turn.png)

*Gun presentation in a turn (`eegs-turn`): the funnel hangs along gravity.*

| CCIP (`ccip`) | Strafe (`strafe`) |
|---|---|
| ![CCIP presentation](../images/hud/hud-scene-ccip.png) | ![Strafe presentation](../images/hud/hud-scene-strafe.png) |

The missile diamond blinks inside the no-escape zone, so a still capture may
show the target box without it.

### Before and after

![Navigation scene before and after](../images/hud/hud-before-after-nav.png)

![Turn scene before and after](../images/hud/hud-before-after-turn.png)

![Gun scene before and after](../images/hud/hud-before-after-eegs.png)

- Angles and milliradians share one scale of 25 degrees across the page and start
  at the boresight cross. Angles used to be spread over 30 degrees from the page
  center, while the mil-sized reticles were drawn for 20.5 degrees.
- The flight path marker, the pitch bars, the target box and the bank scale have
  their milliradian sizes.
- The gun funnel is a flared corridor. It used to be a short straight V.
- The horizon, the pitch ladder and the bank scale now tilt the right way: in a
  right turn the horizon rises on the right. They used to be mirrored, while the
  flight path marker was not. The turn pair is taken at 2 s, beyond 45 degrees of
  bank, where the bank pointer is off its scale.
- The three scales move behind a fixed index and carry round values. The
  heading labels used to show 350 as `50` and 010 as `10`.
- The speed box shows calibrated airspeed, as its `C` says. It used to show true
  airspeed.
- Distance, time and steerpoint come from the input. They used to be a frozen
  example value.

### How these pictures were made

They come from the real `mfd_window` and `hud_runtime`, run on Linux with
software OpenGL. The repository implements the UDP channel and stencil clipping
on Windows only, so that run used throwaway replacements of those two pieces.
Nothing was retouched; the before/after pairs only place two captures side by
side, the tour adds a caption below the picture, and the drawing of the sizes
adds its orange dimensions. The "before" captures use the same scenes with the previous runtime.

## Reading the display

- **Scales.** The boxed value is exact and the marks slide past it. Speed is
  calibrated airspeed in knots, labeled in tens (`40` is 400 kt) with a tick
  every 10 kt. Altitude is barometric (`B`), rounded to 10 ft, labeled in
  thousands and hundreds (`15,5` is 15,500 ft) with a tick every 100 ft. In
  landing, or below 1500 ft of radar altitude, there is a tick every 20 ft and a
  label every 100 ft. Heading has a tick every 5 degrees and a label every 10.
- **Calibrated airspeed** is derived from Mach and altitude in the standard
  atmosphere. The formula ignores the shock wave in front of the probe above
  Mach 1.
- **Heading scale position.** It sits below the bank scale and moves up in
  landing mode, where the flight path marker comes down.
- **Bank scale.** The ticks are fixed, at 10, 20, 30 and 45 degrees on each side.
  The pointer hangs toward the earth: in a right bank it moves right. It
  disappears beyond 45 degrees of bank.
- **Left data block.** `ARM` or `SIM`, Mach, the mode in use, then the selected
  weapon. Load factor is above the speed scale.
- **Right data block.** Radar altitude, range in nautical miles (`F` for a
  target or impact point, `B` for the steerpoint), time, then distance and number
  of the steerpoint (`009>04`). The time is the time to the steerpoint, except in
  CCIP (time to release, `REL --` when unknown) and with a missile selected
  (`A` for its computed flight time, `T` for the missile in flight). Radar altitude
  shows `R ----` when it is unavailable or unreliable. The other fields stay blank
  without valid data.
- **Steerpoint diamond.** It is conformal. Beyond the scales it stays at the
  edge under a limit-X.
- **ILS bars and steering cue** use the flight path marker as their reference:
  on course and on slope, the bars cross on it.
- **Attack steering cue.** The circle with a tail, in the missile presentation, is
  a compressed copy of the target offset from the boresight, drawn around the page
  center.
- **Energy cue.** The caret left of the flight path marker is above the wing
  when the aircraft gains energy, below when it loses energy.
- **Ghost horizon.** Wings level, the horizon leaves the glass above about 21.5
  degrees of nose-up pitch and below about 1 degree of nose-down pitch. A row of
  short dashes, 8 degrees from the center of the field of view, then only shows
  on which side it lies; it is not at its true angle. In a steep bank it stops at
  the edge of the ladder window, which is closer.
- **Clipping.** The pitch ladder is cut at the speed and altitude scales, and its
  rungs are hidden behind the heading scale. Where stencil clipping is not
  available, the lines simply cross.

What the layout rests on: the arrangement of the data blocks, the label formats,
the fixed bank scale with its pointer, the place of the boresight cross, the size
and place of the missile circle and the bomb fall line starting at the flight
path marker follow the author's captures in `examples/hud/visual_ref`. The
[sizes and positions listed below](#sizes-and-positions) come from the public
Falcon BMS Dash-34 manual. The CAS formula, the ILS reference, the `B` letter, the
energy caret and the place of the heading scale are design choices of this
example. CCRP and dogfight presentations do not exist in this example.

## Replacing the ImGui sample panel

![Connected HUD sample control panel](../images/hud/hud-controls.png)

The Dear ImGui window is not part of the HUD integration contract. It is only a
local control panel used by `hud_client` to drive the bundled
`HudSimulation`.

The current panel fills a compact native HUD-client window instead of opening
a floating child panel. Controls are grouped into collapsible categories for
aircraft, maneuver, stick POV, environment, HUD mode, master/target, missile,
landing/ILS and telemetry. The circular stick POV writes normalized pitch/roll
intent into `SimulationControls::pilot`; dragging the knob down is treated
like pulling the stick and commands nose-up pitch.

The `Environment` section writes wind, turbulence, terrain and atmosphere
settings into `SimulationControls::environment`. It is a control tool for the
bundled mini-simulation only: the wind is not a HUD symbology and no
environment value is sent to the HUD runtime. The wind direction uses the
meteorological FROM convention (0 degrees = wind coming from the North,
90 degrees = from the East, 180 degrees = from the South, 270 degrees = from
the West) and can be set either with the slider or by dragging the arrow
inside the compass disk. The mini-simulation resolves those settings through
the pure helpers of `hud_main/HudPhysics.h` (wind vector NED, speed of sound,
air density, Mach, radio altitude, specific energy rate, terrain elevation)
and publishes only the resulting physical facts: the aircraft NED velocity in
`hud::HudInputSample` is the ground velocity (air velocity + wind NED), the
Mach uses the temperature-dependent speed of sound and the radar altitude
follows the user-selected terrain elevation. Turbulence is a bounded,
deterministic sinusoidal perturbation; zero intensity has strictly no effect.

An external simulator, aircraft model, or plugin removes the ImGui shell by
linking only `hud_runtime`:

- Keep `examples/hud/assets` (staged by `mfd_stage_hud_runtime_assets()`);
  these are the authored HUD window, page, reticles and font.
- Keep `hud::HudRuntimeClient` from `hud/HudRuntimeClient.h`; it owns the
  generated UI, the startup client, the realtime publisher and the feedback
  liveness internally.
- Keep `hud::HudInputSample` from `hud/HudTypes.h`.
- Do not link ImGui, d3d11 or dxgi, and do not embed `HudApplication`,
  `HudSimulation`, `SimulationControls`, `PilotControls`,
  `EnvironmentControls`, `HudAircraftDynamics` or `HudPhysics`; they belong to
  the main client only.

The replacement application has one responsibility: build a complete
`hud::HudInputSample` from the external model once per HUD frame, then let
`hud::HudRuntimeClient::Publish()` convert it to generated UI commands.

```cpp
#include "hud/HudRuntimeClient.h"

hud::HudInputSample BuildHudInputFromAircraft(const AircraftModel& aircraft)
{
    hud::HudInputSample input;

    input.aircraft.elapsedSeconds = aircraft.ElapsedSeconds();
    input.aircraft.yawRad = aircraft.YawRadians();
    input.aircraft.pitchRad = aircraft.PitchRadians();
    input.aircraft.rollRad = aircraft.RollRadians();
    input.aircraft.headingRad = aircraft.HeadingRadians();
    input.aircraft.altitudeMeters = aircraft.AltitudeMetersMsl();
    input.aircraft.radioAltitudeMeters = aircraft.RadioAltitudeMetersAgl();
    input.aircraft.northSpeedMps = aircraft.NorthSpeedMetersPerSecond();
    input.aircraft.eastSpeedMps = aircraft.EastSpeedMetersPerSecond();
    input.aircraft.downSpeedMps = aircraft.DownSpeedMetersPerSecond();
    input.aircraft.mach = aircraft.Mach();
    input.aircraft.normalLoadFactor = aircraft.NormalLoadFactor();
    input.aircraft.throttleRatio = aircraft.ThrottleRatio();
    input.aircraft.specificEnergyRateMps = aircraft.SpecificEnergyRateMetersPerSecond();
    input.aircraft.afterburnerActive = aircraft.AfterburnerActive();

    input.target.valid = aircraft.HasAirToAirTarget();
    input.target.rangeMeters = aircraft.TargetRangeMeters();
    input.target.closingSpeedMps = aircraft.TargetClosingSpeedMetersPerSecond();
    input.target.aspectRad = aircraft.TargetAspectRadians();
    input.target.azimuthRad = aircraft.TargetAzimuthRadians();
    input.target.elevationRad = aircraft.TargetElevationRadians();
    input.target.altitudeMeters = aircraft.TargetAltitudeMetersMsl();

    input.weapon.masterMode = hud::HudMasterMode::Nav;
    input.weapon.weaponMode = hud::HudWeaponMode::None;
    input.weapon.gunMode = hud::HudGunMode::None;
    if (aircraft.IsAirToAirGunMode())
    {
        input.weapon.masterMode = hud::HudMasterMode::AirToAir;
        input.weapon.weaponMode = hud::HudWeaponMode::AirToAirGun;
        input.weapon.gunMode = hud::HudGunMode::Eegs;
    }
    else if (aircraft.IsAirToAirMissileMode())
    {
        input.weapon.masterMode = hud::HudMasterMode::AirToAir;
        input.weapon.weaponMode = hud::HudWeaponMode::AirToAirMissile;
    }
    else if (aircraft.IsCcipMode())
    {
        input.weapon.masterMode = hud::HudMasterMode::AirToGround;
        input.weapon.weaponMode = hud::HudWeaponMode::AirToGroundCcip;
    }
    else if (aircraft.IsStrafeMode())
    {
        input.weapon.masterMode = hud::HudMasterMode::AirToGround;
        input.weapon.weaponMode = hud::HudWeaponMode::AirToGroundStrafe;
        input.weapon.gunMode = hud::HudGunMode::Strafe;
    }
    else if (aircraft.LandingModeActive())
    {
        input.weapon.masterMode = hud::HudMasterMode::Landing;
    }
    input.weapon.masterArm = aircraft.MasterArm();
    input.weapon.simulateMode = aircraft.SimulateMode();
    // Weapon facts are already resolved by the aircraft weapon system. The HUD
    // never decides which concrete missile type is loaded.
    input.weapon.selectedWeaponLabel = aircraft.SelectedWeaponHudLabel();
    input.weapon.selectedWeaponMnemonic = aircraft.SelectedWeaponHudMnemonic();
    input.weapon.selectedWeaponQuantity = aircraft.SelectedWeaponRemaining();
    input.weapon.missileDiamondScale = aircraft.SelectedWeaponHudDiamondScale();
    input.weapon.launchZone = aircraft.ComputedLaunchZoneForHud();
    input.weapon.selectedMissileTimeOfFlightSeconds = aircraft.SelectedWeaponTimeOfFlightSeconds();
    input.weapon.gunRoundsRemaining = aircraft.GunRoundsRemaining();
    input.weapon.triggerHeld = aircraft.GunTriggerHeld();
    input.weapon.targetLocked = aircraft.HasGunTargetLock();
    input.weapon.targetWingspanMeters = aircraft.TargetWingspanMeters();
    input.weapon.missileInFlight = aircraft.HasActiveMissile();
    input.weapon.activeMissileTimeRemainingSeconds = aircraft.ActiveMissileTimeRemainingSeconds();
    input.weapon.activeMissilePhase = aircraft.ActiveMissilePhaseForHud();

    input.airGround.valid = aircraft.HasAirToGroundSolution();
    input.airGround.slantRangeMeters = aircraft.AirGroundSlantRangeMeters();
    input.airGround.pipperAzimuthRad = aircraft.CcipPipperAzimuthRadians();
    input.airGround.pipperDepressionRad = aircraft.CcipPipperDepressionRadians();
    input.airGround.fallLineAzimuthRad = aircraft.BombFallLineAzimuthRadians();
    input.airGround.solutionCueValid = aircraft.HasCcipSolutionCue();
    input.airGround.solutionCueDepressionRad = aircraft.CcipSolutionCueDepressionRadians();
    input.airGround.pullupAnticipationCueValid = aircraft.HasPullupAnticipationCue();
    input.airGround.pullupAnticipationCueDepressionRad = aircraft.PullupCueDepressionRadians();
    input.airGround.timeToReleaseSeconds = aircraft.TimeToReleaseSeconds();
    input.airGround.timeToGoSeconds = aircraft.TimeToGoSeconds();

    input.approach.landingGearDown = aircraft.LandingGearDown();
    input.approach.weightOnWheels = aircraft.WeightOnWheels();
    input.approach.landingModeActive = aircraft.LandingModeActive();
    input.approach.landingDeclutterActive = aircraft.LandingDeclutterActive();
    input.approach.flightPathMarkerAvailable = aircraft.FlightPathMarkerAvailable();
    input.approach.runwayReferenceValid = aircraft.HasRunwayReference();
    input.approach.runwayHeadingRad = aircraft.RunwayHeadingRadians();
    input.approach.runwayDistanceMeters = aircraft.RunwayDistanceMeters();
    input.approach.runwayElevationMeters = aircraft.RunwayElevationMeters();

    input.ils.powered = aircraft.IlsPowered();
    input.ils.selected = aircraft.IlsSelected();
    input.ils.signalValid = aircraft.IlsSignalValid();
    input.ils.localizerDeviationDots = aircraft.IlsLocalizerDeviationDots();
    input.ils.glideslopeDeviationDots = aircraft.IlsGlideslopeDeviationDots();
    input.ils.courseRad = aircraft.IlsCourseRadians();
    input.ils.commandSteeringActive = aircraft.IlsCommandSteeringActive();

    input.navigation.steerpointValid = aircraft.HasSteerpoint();
    input.navigation.steerpointNumber = aircraft.SteerpointNumber();
    input.navigation.steerpointRangeMeters = aircraft.SteerpointSlantRangeMeters();
    input.navigation.timeToSteerpointSeconds = aircraft.TimeToSteerpointSeconds();
    input.navigation.steerpointAzimuthRad = aircraft.SteerpointAzimuthRadians();
    input.navigation.steerpointElevationRad = aircraft.SteerpointElevationRadians();

    return input;
}
```

The realtime publishing loop stays small; the external simulation keeps its
own main loop and decides when a frame is published:

```cpp
hud::HudRuntimeConfig config;
config.assetRoot = ".../assets";

hud::HudRuntimeClient hud;
std::string error;

if (!hud.Initialize(config, error))
{
    // handle error
}

while (running)
{
    hud::HudInputSample input {};
    // fill input from external aircraft simulation
    hud.Publish(input, error);
}

hud.Shutdown();
```

`HudRuntimeConfig::assetRoot` points to the directory containing the staged
HUD assets (`windows/`, `pages/`, `reticles/`, `fonts/`). With the default
`Initialize(error)` overload the client looks for `assets/windows/
hud_window.json` next to the working directory (the staged layout), then falls
back to the in-repository asset path.

The important boundary is `HudInputSample`. It uses SI units and radians:

- altitude is meters, speed is meters per second, and attitude is radians;
- velocity is inertial ground velocity in an NED frame, so `downSpeedMps` is
  positive downward and negative while climbing;
- attitude uses the aerospace 3-2-1 body-to-NED rotation
  `Rz(yaw) * Ry(pitch) * Rx(roll)`; body axes are X-forward, Y-right and Z-down;
- target azimuth/elevation are line-of-sight errors relative to the aircraft
  nose;
- `WeaponInputSample` must already contain resolved avionics state, including
  the generic selected-weapon label/quantity, the computed launch zone
  and the computed time of flight. Do not wire raw cockpit, panel, HOTAS or
  ImGui commands directly to generated HUD handles.
- `AirGroundInputSample`, `ApproachInputSample` and `IlsInputSample` are also
  semantic aircraft/avionics state. They are not generated UI coordinates.

For a concrete local reference, read
`hud_main::HudApplication::UpdateHudInputBufferFromUi()`,
`hud_main::HudSimulation::Reset()` and
`hud_main::HudSimulation::RefreshWeaponPresentation()`. `HudInputSample{}` is a
deliberately neutral runtime contract (grounded aircraft, no target, unarmed),
so the client writes its own airborne scene explicitly in `Reset()` instead of
inheriting scene values from runtime defaults. Those functions are the
client boundary where UI controls and the client-local armament model become a
semantic `HudInputSample`; an external integration replaces those data
producers, not the HUD projection or generated UI command path.

`HudSimulation`, `HudPhysics` and the ImGui panel are client-local producers
only. `hud_main::HudSimulation` is replaceable by a real INU / Air Data /
environment producer: a real integration removes them and links `hud_runtime`;
the external model only fills `HudInputSample`, `BuildHudFrame()` still
computes the EEGS funnel and the runtime still sends the Bezier rails through
the generated UI API. `hud_runtime` stays passive in both setups: it consumes
resolved physical data and never simulates wind, atmosphere or terrain
itself.

### Replaceable sample flight model

The bundled `hud_main::HudAircraftDynamics` owns position and ground velocity
in local NED axes, a normalized body-to-NED quaternion, body angular velocity
and throttle response. Its configuration groups mass, diagonal body inertia,
wing area, thrust, lift/drag/side-force coefficients, control moments, angular
damping and explicit numerical limits. Commands are normalized intent that
produce bounded moments and aerodynamic effects; they never overwrite angular
velocity or trajectory.

The 20 ms integration uses air-relative velocity:

```
airVelocityNed  = groundVelocityNed - windVelocityNed
airVelocityBody = RotateNedToBody(attitudeBodyToNed, airVelocityNed)
qbar            = 0.5 * density * airspeed^2
I * omegaDot    = moment - omega x (I * omega)
velocityDotNed  = RotateBodyToNed(forceBody) / mass + gravityNed
```

Angle of attack is `atan2(bodyDownVelocity, bodyForwardVelocity)` and sideslip
comes from the normalized body-right velocity. Lift, induced/parasite/high-angle
drag and side force are finite and bounded. Lift is progressively attenuated
beyond the configured stall angle. Below the minimum aerodynamic speed,
aerodynamic forces become zero while gravity and thrust remain active. Position
and velocity use a semi-implicit update; attitude uses the integrated body
angular velocity and is normalized after every quaternion update.

The model is intentionally pedagogical. It does not model compressibility,
fuel burn, detailed actuators/engine spool, structural damage, spatial wind,
ground collision or certified airframe coefficients. A real simulator replaces
all of `hud_main` and fills `HudInputSample`; it does not modify or link flight
dynamics into `hud_runtime`.

Euler angles are derived publication values. An equivalent 3-2-1 branch is
selected for readable telemetry through vertical attitudes, but no physical
equation consumes those Euler values.

Run the focused validation:

```powershell
ctest --preset test-debug-win32 -R "hud|HudSimulation" --output-on-failure
```

## HUD angular projection

Every conformal HUD symbol shares one explicit field of view, resolved in a
single place in `runtime/src/HudProjection.cpp`. This removes the previous mix of
independent scales (a ~58 degree pitch scale, an 18 degree azimuth scale and a
14 degree elevation scale) that made the pitch ladder, radar/target cues and
A-G cues disagree with each other.

- the page spans `[-1, +1]`, which is **25 degrees** wide and high;
- one degree is `2 / 25 = 0.08` HUD units, on both axes;
- one milliradian is `0.08 / 17.4533 = 0.004584` HUD units;
- the zero angle is the **boresight cross**, at `(0, 0.82)`, not the page center.
  The glass therefore shows about 2.3 degrees above the boresight and 22.8
  degrees below it, which leaves room for the angle of attack of an approach.

`HudConformalProjection()` returns these values, including `boresightPosition`.
`ProjectBoresightAngularOffsetToHud()` returns page positions, while
`ProjectPitchOffsetToHud()` returns a length along the ladder.

The 25 degrees are the total field of view given by public sources for the
wide-angle conventional HUD of the F-16C ([f-16.net](https://www.f-16.net/forum/viewtopic.php?t=9959),
[Aerotronics](https://aerotronicsllc.com/whyhud.html)). The HUD chapter of the
Dash-34 names that HUD for the Block 50/52 but gives no angle in the pages that
were read. The real field is a circle; this page shows the square around it.

### Sizes and positions

![Sizes drawn over the navigation scene](../images/hud/hud-geometry.png)

These values come from the HUD chapter of the Falcon BMS manual
[TO 1F-16CMAM-34-1-1](https://cdn.falcon-bms.com/docs/4.37/TO%201F-16CMAM-34-1-1%20BMS.pdf),
version 4.37:

| Symbol | Value | Page |
|---|---|---|
| Flight path marker | Circle 10 mR across, wings 10 mR, tail 5 mR | 108 |
| W-steering cue | 11 mR below the boresight cross | 108 |
| Target designator box | 25 mR per side | 109 |
| Bank scale | 70 mR radius, center 50 mR below the center of the field of view, up to 45 degrees | 110 |
| Pitch bars | Every 5 degrees, 25 mR long, dashed below the horizon | 112 |
| Ghost horizon | On a circle of 8 degrees radius | 112 |
| Nadir symbol | Circle 31.4 mR across, 15.7 mR line | 112 |
| ILS steering cue | The great circle steering cue: 6 mR circle, 12 mR line | 108 |

The author's captures in `examples/hud/visual_ref` give the other air-to-ground
sizes. Each capture carries its own ruler: the 5 and 10 degree pitch bars for CCIP,
the 50 mR circle for strafe. On that ruler the flight path marker of the capture
measures 10 mR and its pitch bars 26 mR, which matches the manual. The values are
rounded to the nearest half or whole milliradian:

| Symbol | Value | Capture |
|---|---|---|
| Boresight cross | 15 mR across | `hud_ag_ccip_reference.png` |
| Gap in the pitch bars | 17 mR on each side, 7 mR ticks | `hud_ag_ccip_reference.png` |
| CCIP pipper | 12 mR across | `hud_ag_ccip_reference.png` |
| Solution cue | 15 mR wide | `hud_ag_ccip_reference.png` |
| Pull-up anticipation cue | 20 mR wide, 4 mR ends | `hud_ag_ccip_reference.png` |
| Strafe reticle | 50 and 40 mR circles, 6 mR ticks, indices at 16 mR | `hud_ag_strf_reference.png` |

The gun and missile reticles have no such ruler. They keep the milliradian sizes
they were authored with, redrawn at the new scale. The length of the bank marks is a
design choice. The attitude awareness arc
belongs to the dogfight presentation, which this example does not have.

Pitch ladder bars are drawn every 5 degrees at `y = degrees * 0.08`. Bars above
the horizon are solid, bars below are dashed, and the `-2.5` degree bar is a
separate landing-mode reticle. The ladder turns about the boresight cross. The
authored `examples/hud/assets/reticles/hud_pitch_ladder.json` encodes exactly
this scale, and `HudProjectionTests.PitchLadderJsonMatchesCppAngularScale` fails
if the JSON and C++ scales ever drift apart.

### Conformal versus non-conformal symbology

Only symbols that represent a boresight-relative angle go through the shared
projection: the target designator, missile diamond, TD circle, CCIP pipper,
strafe pipper, bomb fall line, CCIP solution cue, pull-up anticipation cue and
steerpoint diamond.
They all call `ProjectBoresightAngularOffsetToHud()` (or the pitch equivalent
`ProjectPitchOffsetToHud()`), so a given angle always lands at the same HUD
position regardless of which cue it drives.

Non-conformal elements keep their own reference frames and are intentionally
excluded: the dynamic launch zone, range cue, speed/altitude tapes, heading
tape, textual readouts, timers and range scales. They encode magnitudes or
ranges, not line-of-sight angles, so forcing them through the angular
projection would be meaningless.

### Flight Path Marker projection

The FPM is a conformal projection of inertial ground velocity, not a function
of the displayed pitch ladder. The runtime-private `HudSpatialTransform`
converts `(northSpeedMps, eastSpeedMps, downSpeedMps)` to body axes using the
physical 3-2-1 attitude from `AircraftInputSample`. With body X-forward,
Y-right and Z-down, its raw angles are:

```
azimuth   = atan2(bodyRightVelocity, bodyForwardVelocity)
elevation = atan2(-bodyDownVelocity,
                  hypot(bodyForwardVelocity, bodyRightVelocity))
```

Those angles use the common conformal projector before the existing FPM glass
limits are applied. The pitch and roll values folded for horizon/ladder display
never enter this calculation. The EEGS ballistic stations use the same private
NED-to-body transform so trajectory and velocity projection cannot acquire
different attitude conventions.

The runtime-private direction result is invalid for non-finite, near-zero or
rear-facing velocity. The generated FPM and its limit X are then hidden because
a forward-looking HUD cannot represent that direction honestly. Valid forward
velocity outside the FPM aperture remains clamped with `fpmLimited == true` and
uses the existing limit-X cue. No public contract field is added for this
private projection decision.

### Out-of-field-of-view behavior

Conformal symbols are not hidden just because they leave the field of view.
`ProjectBoresightAngularOffsetToHud()` returns a `ProjectedHudPoint` with an
explicit `insideFov` flag; the owning symbology clamps the cue to the field-of-
view edge, keeps it visible, and reports the clamp through a `limited` flag.
This keeps the cue visible at the aperture edge rather than blanking it when
the angle leaves the field of view.

The reference behaviors implemented here are:

- **AIM-120 / missile diamond**: when the target falls outside the HUD FOV the
  diamond stays at the FOV edge (`missileDiamondLimited`) and a geometric
  limit-X is overlaid on it (`missileLimitXVisible`, `missileLimitX` reticle).
- **AIM-9 / SRM diamond**: the HUD sample does not separate the seeker line of sight
  from the target line of sight, so the same clamped target projection is used
  and the same limit-X marks a restricted diamond. A real, independent AIM-9
  seeker LOS is out of scope until a dedicated semantic input exists.
- **EEGS TD circle**: a locked A-A gun track outside the FOV is clamped and
  flagged (`tdCircleLimited`) with its own limit-X (`tdCircleLimitX`).
- **CCIP pipper**: when the pipper reaches the total-FOV edge it stays visible,
  clamped, and a limit-X is overlaid (`ccipPipperLimited`, `ccipLimitX`). The
  CCIP solution cue and pull-up anticipation cue are likewise clamped and
  flagged (`solutionCueLimited`, `pullupAnticipationCueLimited`), never dropped
  silently.
- **STRF pipper**: clamped to the edge and flagged (`strafePipperLimited`).
  There is no dedicated strafe limit-X reticle in the current model, so only the
  flag is exposed.

These distinct semantics must not be confused:

- the **geometric limit-X** means "this conformal cue is clamped at the FOV
  edge"; it uses the `hud_limit_x` reticle;
- the **Break-X** (`breakXVisible`) is the missile *too-close* caution tied to
  `launchZone.tooClose`; it is a separate field and reticle and can be active at
  the same time as a limit-X. The Break-X is never reused to signal out-of-FOV;
- the **A/G target locator line (AGTLL)** is a CCRP/DTOS presentation that
  replaces the TD box when the target is outside the HUD FOV. The HUD does
  not model CCRP/DTOS target designation, so the AGTLL is out of scope until
  that mode and its primitives exist;
- the **dynamic launch zone** is a range scale, not an angular projection, so it
  never depends on `insideFov` and is not affected by FOV limiting.

Missile threat detection is out of scope. `WeaponInputSample` exposes
`missileInFlight`, `activeMissileTimeRemainingSeconds` and `activeMissilePhase`,
which describe the ownship's own launched missile timeline, not a detected
hostile missile. There is no `missileThreatDetected` / inbound-missile
line-of-sight input, so no inbound-missile symbology is projected. Adding one
would require a new documented and tested semantic input.

## HUD modes and reticles

The HUD remains a single-page asset. `examples/hud/assets/pages/hud.json`
contains one `HUD` page, and mode-specific symbology is represented by named
reticle instances on that page. The controller changes visibility, position,
rotation and scale from the projected `HudFrame`; it does not switch pages.

The current contextual reticles are:

- Air-to-air missile: target designator, missile diamond, missile limit-X,
  missile circle, dynamic launch zone, range cue, break X and attack steering
  cue.
- Air-to-air gun / EEGS: funnel, MRGS, FEDS, TD circle, TD circle limit-X, 1G
  pipper, Max-G pipper, solution circle and BATR.
- Air-to-ground / STRF: 50 mR / 40 mR strafe reticle, 2 mR in-range cue,
  moving-target indices, 1 mR pipper and bullet-track line.
- Air-to-ground / CCIP: bomb-fall line, CCIP pipper, CCIP limit-X, solution cue
  and pull-up anticipation cue.
- Landing / ILS: -2.5 degree landing pitch line, ILS localizer/glideslope
  bars, command steering cue and W-steering fallback.

The authored reticle proportions are intentionally conservative. The C++ layer
changes only the dimensions that are data-driven, such as EEGS funnel Bezier
rails and line endpoints, so adding a mode does not disturb the existing HUD
layout.
Weapon-delivery reticles are gated by resolved avionics state: `masterArm` or
`simulateMode` must be active before A-A missile, EEGS, STRF or CCIP delivery
cues are published. Every frame starts by hiding contextual weapon, landing and
ILS reticles before the active mode is applied, so changing modes cannot leave
an old reticle visible through retained runtime state.
The HUD EEGS funnel is not a certified ballistic solver, but it is not a
static cone. Its exposed Bezier rails are derived from sixteen semantic NED
ballistic stations, the current aircraft attitude and the selected target
wingspan in `HudInputSample`. The runtime summarizes the projected stations
with one constrained centerline and applies one common transverse axis to both
walls. This keeps the visible cue a long, narrowing gunnery corridor without
letting local trajectory noise twist the rails or create an S. The runtime
never reads simulated weather. The bundled client resolves wind into aircraft
ground velocity and its projectile history before publishing the semantic
stations; `hud_runtime` remains a stateless consumer.

Visual reference captures used for the current HUD mode work are kept in
`examples/hud/visual_ref`. They are documentation/reference material only and
must not be added to the runtime asset graph.

## Semantic input contract

`hud::HudInputSample` is the integration boundary. Its defaults are
deliberately neutral: a default-constructed sample describes a grounded,
stationary aircraft with no target and no armed weapon, so an integrator sees
no scene state leaking from the runtime. Scene values are the caller's
responsibility; in the bundled client they are written by
`hud_main::HudSimulation`. The sample is split into semantic sub-samples:

- `aircraft`: attitude, velocity, altitude, energy and throttle in SI units.
- `target`: air-to-air target range, closure, aspect and line-of-sight in SI
  units and radians.
- `weapon`: resolved master mode, weapon mode, gun mode, arm/sim state, the
  generic selected-weapon label/quantity, the computed launch zone and
  time of flight, gun rounds, trigger, target lock, target wingspan and the
  caller-resolved `strafeInRangeFeet` threshold. The runtime never resolves a
  concrete ammunition type (M56, PGU-28, …) or an in-range default itself.
- `airGround`: CCIP/STRF impact-point range and angular offsets, bomb-fall-line
  azimuth, solution cue, PUAC and optional timing.
- `approach`: landing gear, weight-on-wheels, landing mode, landing declutter,
  FPM availability and runway reference data.
- `ils`: receiver power, ILS selection, signal validity, localizer/glideslope
  deviation dots, course and command-steering state.
- `navigation`: selected steerpoint number, slant range, line of sight and time
  to go. It is invalid by default, which leaves its symbols and fields blank. A
  negative time means unavailable.

`selectedWeaponMnemonic` and `afterburnerActive` remain in the contract, but the
authored page does not display them.

All angular offsets are relative to aircraft boresight unless a field says
otherwise. ILS localizer deviation dots move the vertical localizer bar right
when positive. ILS glideslope deviation dots move the horizontal glideslope bar
up when positive. Both are clamped by the projection layer before generated UI
commands are emitted.

The gunnery and weapon-delivery projection is deliberately simplified. It is a
realistic HUD presentation model for this HUD client, not a certified F-16 ballistic
computer. The simplifications are localized in `BuildHudFrame()` helpers and
covered by focused tests for visibility, clamp and finite output behavior.

### EEGS funnel projection

External simulations do not send Bezier points directly. They provide semantic
aircraft and target values through `HudInputSample`, and
`HudProjection.cpp` computes the five-point Bezier rails used by the
generated `eegsFunnel` reticle.

The bundled producer publishes sixteen current-aircraft-centered NED stations
from 600 to 3000 feet, ordered near to far. The runtime transforms each valid
station to current body axes, projects its azimuth and elevation, and computes
the physical angular half-width `atan2(wingspan / 2, slantRange)`. The 600-foot
end is therefore wide and the 3000-foot end narrow. A defensive display bound
keeps an excessive external wingspan from making the complete cue larger than
the HUD aperture.

One least-squares quadratic centerline summarizes the projected station
centers. Its near offset, useful length, control-point progress and bend are
bounded for the finite HUD page. Its direction continuously blends the
roll-resolved gravity direction with the broad ballistic lead, avoiding
threshold-driven flips; an unreliable near-zero ballistic axis is faded out
continuously. Exact degree elevation converts that quadratic to the authored
five-point quartic Bezier format without changing its shape.

Both rails use one transverse axis for the complete frame. Their control
points are `centerline +/- halfWidth`. The half-width is a second quadratic
fitted to the physical widths of the stations: angular width follows the inverse
of range, so the walls flare toward the near end instead of forming a straight V.
It is kept convex and strictly decreasing. The resulting walls stay
separated and monotonically narrowing for every rendered Bezier parameter;
they cannot exchange sides or form independent S curves. After applying the
high Gun Bore Cross anchor, the complete control hull is translated only when
required to keep it inside the finite HUD aperture, including during inverted
flight.

A settled spatially uniform wind does not require an artificial lateral funnel
offset. The virtual rounds inherit aircraft ground velocity, while their drag
uses air-relative velocity, so the shared air-mass translation cancels after
the projectile history has settled. Wind changes ground-referenced aircraft
data and transition history; persistent relative drift requires a wind
gradient or target-motion model supplied by the producer.
