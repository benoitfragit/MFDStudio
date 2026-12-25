/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief Semantic input and projected-frame types for the reusable HUD core.
 */

#include <array>
#include <cstddef>
#include <string>

namespace hud
{
/**
 * @defgroup hud_integration HUD integration API
 * @brief Semantic SI-unit API used to drive the generated HUD.
 *
 * External aircraft code should fill `HudInputSample` once per rendered HUD
 * frame, then pass it to `HudRuntimeClient::Publish()` (or, for in-process
 * integrations, to `HudController::Populate()`). The generated `HudUi` API
 * remains the only writer to the authored HUD page handles.
 *
 * @note The integration boundary is semantic state, not raw cockpit commands.
 * Panel/HOTAS inputs must be resolved by the aircraft adapter before filling
 * `WeaponInputSample`.
 */

/**
 * @addtogroup hud_integration
 * @{
 */

/**
 * @brief Lightweight 2D vector expressed in HUD logical coordinates.
 */
struct HudVec2
{
    /** Horizontal HUD-space coordinate, usually normalized around screen center. */
    float x = 0.0f;
    /** Vertical HUD-space coordinate, usually normalized around screen center. */
    float y = 0.0f;
};

/**
 * @brief Five control points describing one EEGS funnel Bezier rail.
 */
using HudFunnelControlPoints = std::array<HudVec2, 5>;

/** Number of physical ballistic range stations used to construct each EEGS rail. */
constexpr std::size_t kGunTrajectoryPointCount = 16U;

/** @brief One range-station sample relative to the current aircraft in fixed-orientation NED axes. */
struct GunTrajectoryPointNed
{
    float northMeters = 0.0f;
    float eastMeters = 0.0f;
    float downMeters = 0.0f;
    float ageSeconds = 0.0f;
    bool valid = false;
};

/**
 * @brief Stateless near-to-far EEGS ballistic trajectory snapshot.
 *
 * The origin is recentered on the current aircraft each tick, while axes stay
 * North/East/Down and never follow aircraft attitude. Distances are meters,
 * ages are seconds, and every valid value must be finite. Stateful producers
 * should publish at least sixteen stable range stations ordered from 600 to
 * 3000 feet from a sufficiently dense projectile history. Temporal integration
 * and filtering do not belong in the runtime.
 */
struct GunTrajectoryInputSample
{
    std::array<GunTrajectoryPointNed, kGunTrajectoryPointCount> points {};
};

/**
 * @brief HUD master mode selected by the aircraft avionics.
 */
enum class HudMasterMode
{
    /** Navigation/master mode without A-A weapon symbology. */
    Nav,
    /** Air-to-air weapon mode with target and launch-zone symbology. */
    AirToAir,
    /** Air-to-ground master mode with CCIP or STRF symbology. */
    AirToGround,
    /** Landing/approach presentation with landing-specific flight symbology. */
    Landing
};

/**
 * @brief Resolved weapon presentation mode selected by aircraft avionics.
 */
enum class HudWeaponMode
{
    /** No weapon-specific HUD symbology. */
    None,
    /** Air-to-air missile cues and dynamic launch zone. */
    AirToAirMissile,
    /** Air-to-air gun cues using the EEGS family. */
    AirToAirGun,
    /** Air-to-ground Continuously Computed Impact Point bombing cues. */
    AirToGroundCcip,
    /** Air-to-ground strafe gunnery cues. */
    AirToGroundStrafe,
    /** Air-to-ground Continuously Computed Release Point steering and release cues. */
    AirToGroundCcrp
};

/**
 * @brief Gun sight family selected by the aircraft avionics.
 */
enum class HudGunMode
{
    /** No gun sight is selected. */
    None,
    /** Air-to-air Enhanced Envelope Gunsight. */
    Eegs,
    /** Air-to-ground strafe gun sight. */
    Strafe
};

/**
 * @brief Simplified missile flight phase used by HUD status text.
 */
enum class MissileFlightPhase
{
    /** Initial motor boost phase. */
    Boost,
    /** Midcourse guidance phase. */
    Midcourse,
    /** Active seeker phase. */
    Active,
    /** Terminal intercept phase. */
    Terminal,
    /** Impact or post-impact status phase. */
    Impact
};

/**
 * @brief Aircraft physical inputs expected by the HUD adapter.
 *
 * All quantities use SI units. The velocity vector uses an NED navigation frame:
 * north/east are positive horizontally and down is positive toward the earth.
 * A climb therefore has a negative `downSpeedMps`. Velocity is inertial ground
 * velocity; callers retain responsibility for resolving wind-relative air data.
 * Attitude uses the aerospace 3-2-1 convention
 * `bodyToNed = Rz(yaw) * Ry(pitch) * Rx(roll)`, with body axes X-forward,
 * Y-right and Z-down. Equivalent Euler branches are accepted because runtime
 * projection reconstructs the rotation directly and never uses folded display
 * angles as physical inputs.
 *
 * @note The defaults are deliberately neutral (grounded, stationary aircraft):
 * an integrator embedding the HUD runtime must fill this sample from its own
 * aircraft state. Scene values belong to the caller, not to the contract.
 *
 * @pre Values should be finite. The projection helpers defensively replace
 * non-finite values with safe fallbacks, but integrations should not rely on
 * that sanitization for normal operation.
 */
struct AircraftInputSample
{
    /** Monotonic aircraft sample time in seconds. */
    float elapsedSeconds = 0.0f;
    /** Physical 3-2-1 yaw angle in radians, rotation about NED down. */
    float yawRad = 0.0f;
    /** Physical 3-2-1 pitch angle in radians, positive nose-up. */
    float pitchRad = 0.0f;
    /** Physical 3-2-1 roll angle in radians, positive right-wing-down. */
    float rollRad = 0.0f;
    /** Navigation heading in radians, wrapped by the HUD as needed. */
    float headingRad = 0.0f;
    /** Mean sea level altitude in meters. */
    float altitudeMeters = 0.0f;
    /** Radar/radio altitude above ground level in meters. */
    float radioAltitudeMeters = 0.0f;
    /** North velocity component in meters per second, NED frame. */
    float northSpeedMps = 0.0f;
    /** East velocity component in meters per second, NED frame. */
    float eastSpeedMps = 0.0f;
    /** Down velocity component in meters per second, NED frame; negative while climbing. */
    float downSpeedMps = 0.0f;
    /** Current Mach number. Set <= 0 to let the HUD derive an approximate fallback. */
    float mach = 0.0f;
    /** Normal acceleration in g. */
    float normalLoadFactor = 1.0f;
    /** Throttle ratio in [0, 1]. */
    float throttleRatio = 0.0f;
    /** Specific energy rate in meters per second. */
    float specificEnergyRateMps = 0.0f;
    /** True when afterburner is active. */
    bool afterburnerActive = false;
    /**
     * @brief Calibrated airspeed in meters per second.
     *
     * When `> 0`, the airspeed scale shows it with the letter `C`. When `<= 0`,
     * no air data are available: the scale shows the inertial speed and says so
     * with the letter `G`, so a ground speed is never presented as an airspeed.
     */
    float calibratedAirspeedMps = 0.0f;
    /** Maximum normal acceleration reached since the last reset, in g; `<= 0` hides the readout. */
    float maximumNormalLoadFactor = 0.0f;
    /** Altitude-low warning setting in meters above ground; `<= 0` hides the `AL` readout. */
    float altitudeLowSettingMeters = 0.0f;
};

/**
 * @brief Aircraft display state derived from SI inputs for HUD text.
 */
struct AircraftState
{
    /** Aircraft sample time in seconds. */
    float elapsedSeconds = 0.0f;
    /** Pitch angle in degrees after normalization. */
    float pitchDegrees = 0.0f;
    /** Roll angle in degrees after normalization. */
    float rollDegrees = 0.0f;
    /** Heading in degrees in [0, 360). */
    float headingDegrees = 0.0f;
    /** Flight-path angle in degrees derived from velocity, not attitude. */
    float flightPathAngleDegrees = 0.0f;
    /** True airspeed in knots. */
    float speedKts = 430.0f;
    /** Mach number. */
    float mach = 0.65f;
    /** Barometric altitude in feet. */
    float altitudeFeet = 15000.0f;
    /** Radar altitude in feet. */
    float radarAltitudeFeet = 14500.0f;
    /** Vertical speed in feet per minute. */
    float verticalSpeedFpm = 0.0f;
    /** Normal acceleration in g. */
    float normalLoadG = 1.0f;
    /** Throttle ratio in [0, 1]. */
    float throttle = 0.62f;
    /** Normalized specific energy cue value used by HUD chevrons. */
    float energyRate = 0.0f;
    /** True when afterburner is active. */
    bool afterburnerActive = false;
};

/**
 * @brief Air-to-air target physical inputs expected by the HUD adapter.
 */
struct TargetInputSample
{
    /** True when target track data are valid. */
    bool valid = false;
    /** Slant range to target in meters. */
    float rangeMeters = 0.0f;
    /** Closing speed in meters per second; positive means range is decreasing. */
    float closingSpeedMps = 0.0f;
    /** Target aspect angle in radians. */
    float aspectRad = 0.0f;
    /** Target azimuth error in radians relative to aircraft nose; right is positive. */
    float azimuthRad = 0.0f;
    /** Target elevation error in radians relative to aircraft nose; up is positive. */
    float elevationRad = 0.0f;
    /** Target altitude in meters MSL. */
    float altitudeMeters = 0.0f;
};

/**
 * @brief Target display state derived from SI inputs.
 */
struct TargetState
{
    /** True when target track data are valid. */
    bool valid = true;
    /** Slant range in nautical miles. */
    float rangeNm = 5.4f;
    /** Closing speed in knots. */
    float closureKts = 360.0f;
    /** Target aspect in degrees. */
    float aspectDegrees = 125.0f;
    /** Target azimuth in degrees. */
    float azimuthDegrees = 0.0f;
    /** Target elevation in degrees. */
    float elevationDegrees = 0.0f;
    /** Target altitude in feet MSL. */
    float altitudeFeet = 20000.0f;
};

/**
 * @brief Dynamic launch zone values in nautical miles.
 *
 * The launch zone is an already-resolved avionics fact: the aircraft weapon
 * system (or the client-local armament model) computes it and hands it to the
 * HUD through `WeaponInputSample::launchZone`. The HUD only draws it.
 */
struct LaunchZone
{
    /** Maximum aerodynamic range in nautical miles. */
    float rmax1Nm = 0.0f;
    /** No-escape maximum range in nautical miles. */
    float rmax2Nm = 0.0f;
    /** No-escape minimum range in nautical miles. */
    float rmin2Nm = 0.0f;
    /** Minimum launch range in nautical miles. */
    float rmin1Nm = 0.0f;
    /** True when target range is between `rmin2Nm` and `rmax2Nm`. */
    bool inNoEscapeZone = false;
    /** True when target range is below `rmin1Nm`. */
    bool tooClose = false;
};

/**
 * @brief Weapon and master-mode inputs expected by the HUD adapter.
 *
 * These are already semantic avionics values. They are not raw panel commands:
 * the aircraft integration layer must resolve HOTAS/panel state into the active
 * master mode, selected weapon presentation, launch zone and timing before
 * calling the HUD adapter. The HUD never decides which concrete missile type is
 * loaded; it only displays the generic facts provided here.
 */
struct WeaponInputSample
{
    /** Resolved HUD master mode. */
    HudMasterMode masterMode = HudMasterMode::Nav;
    /** Resolved weapon symbology mode. This is avionics state, not a panel command. */
    HudWeaponMode weaponMode = HudWeaponMode::None;
    /** Resolved gun sight family. Use `None` unless the active weapon is a gun. */
    HudGunMode gunMode = HudGunMode::None;
    /** True when MASTER ARM is ARM. SIM still enables simulated symbology through `simulateMode`. */
    bool masterArm = false;
    /** True when avionics are in SIM mode and should show armed symbology without expenditure. */
    bool simulateMode = false;
    /** HUD inventory label of the selected weapon, e.g. an airframe-specific missile name. */
    std::string selectedWeaponLabel {};
    /** Short HUD status mnemonic of the selected weapon family. */
    std::string selectedWeaponMnemonic {};
    /** Remaining quantity of the selected weapon. `<= 0` hides the DLZ range cue. */
    int selectedWeaponQuantity = 0;
    /** Missile diamond scale multiplier resolved by the caller; non-positive values fall back to 1. */
    float missileDiamondScale = 1.0f;
    /** Dynamic launch zone already computed by the aircraft weapon system. */
    LaunchZone launchZone {};
    /** Selected weapon time of flight in seconds, already computed by the caller. */
    float selectedMissileTimeOfFlightSeconds = 0.0f;
    /** Remaining gun rounds. Negative values are sanitized to zero by projection. */
    int gunRoundsRemaining = 0;
    /** True while the gun trigger is held by the resolved aircraft control state. */
    bool triggerHeld = false;
    /** True when radar/avionics provide a valid gun target lock. */
    bool targetLocked = false;
    /** Target wingspan in meters for EEGS funnel width; the projection applies a fallback when <= 0. */
    float targetWingspanMeters = 0.0f;
    /** Target line-of-sight acceleration in meters per second squared; zero means unavailable. */
    float targetAccelerationMps2 = 0.0f;
    /**
     * @brief Caller-resolved STRF in-range threshold in feet.
     *
     * When `> 0`, the HUD shows the strafe in-range cue while the STRF slant
     * range is at or below this value. When `<= 0`, the HUD keeps the cue hidden
     * and never invents an ammunition threshold: the concrete ammunition family
     * and its in-range distance are resolved by the caller, not the runtime.
     */
    float strafeInRangeFeet = 0.0f;
    /** True when the HUD should display an active missile timeline. */
    bool missileInFlight = false;
    /** Time remaining for the newest active missile in seconds. */
    float activeMissileTimeRemainingSeconds = 0.0f;
    /** Flight phase for the newest active missile. */
    MissileFlightPhase activeMissilePhase = MissileFlightPhase::Impact;
    /**
     * @brief True when the selected missile is radar guided.
     *
     * Radar-guided missiles add four ticks to the missile diamond, show the
     * attack steering cue and center their reticle lower than an infrared one.
     */
    bool radarGuidedMissile = false;
    /**
     * @brief Caller-resolved missile reticle radius in milliradians.
     *
     * Fixed seeker reticle of an infrared missile, or current allowable
     * steering error of a radar-guided one. `<= 0` selects a 32.5 mR radius.
     */
    float missileReticleRadiusMils = 0.0f;
    /** True while the avionics hold weapon-release consent; the flight path marker flashes. */
    bool weaponReleaseConsent = false;
};

/**
 * @brief Air-to-ground weapon-delivery inputs expected by the HUD adapter.
 *
 * Coordinates are semantic angular offsets relative to aircraft boresight. The
 * projection converts them into the authored HUD coordinate space and clamps
 * them before publishing generated UI commands.
 */
struct AirGroundInputSample
{
    /** True when A-G delivery data are valid enough to show CCIP/STRF cues. */
    bool valid = false;
    /** Slant range to the computed impact point in meters. */
    float slantRangeMeters = 0.0f;
    /** Computed impact point azimuth in radians relative to boresight; right is positive. */
    float pipperAzimuthRad = 0.0f;
    /** Computed impact point depression in radians below boresight; down is positive. */
    float pipperDepressionRad = 0.0f;
    /** Bomb-fall-line azimuth in radians relative to boresight; right is positive. */
    float fallLineAzimuthRad = 0.0f;
    /** True when a CCIP solution cue is available. */
    bool solutionCueValid = false;
    /** CCIP solution cue depression in radians below boresight; down is positive. */
    float solutionCueDepressionRad = 0.0f;
    /** True when pull-up anticipation cue data are available. */
    bool pullupAnticipationCueValid = false;
    /** Pull-up anticipation cue depression in radians below boresight; down is positive. */
    float pullupAnticipationCueDepressionRad = 0.0f;
    /** Optional time to release in seconds; <= 0 hides release timing. */
    float timeToReleaseSeconds = 0.0f;
    /** Optional time to steerpoint/target in seconds; <= 0 hides time-to-go. */
    float timeToGoSeconds = 0.0f;
    /** True when SOI/star cue is semantically available for A-G display. */
    bool sensorOfInterestVisible = false;
    /** True when a target/steerpoint cue is semantically available for A-G display. */
    bool targetCueVisible = false;
    /** CCRP target azimuth in radians relative to boresight; right is positive. Read when `targetCueVisible`. */
    float targetAzimuthRad = 0.0f;
    /** CCRP target depression in radians below boresight; down is positive. Read when `targetCueVisible`. */
    float targetDepressionRad = 0.0f;
    /** CCRP azimuth steering error in radians from the flight path to the steering line; right is positive. */
    float steeringErrorRad = 0.0f;
};

/**
 * @brief Steerpoint navigation inputs expected by the HUD adapter.
 *
 * The default describes an aircraft without navigation solution: every
 * steerpoint cue and readout then stays blank instead of showing placeholders.
 */
struct NavigationInputSample
{
    /** True when the steerpoint solution below is valid. */
    bool steerpointValid = false;
    /** Selected steerpoint number; values outside `[1, 99]` hide the distance readout. */
    int steerpointNumber = 0;
    /** Horizontal distance to the steerpoint in meters. */
    float distanceMeters = 0.0f;
    /** Slant range to the steerpoint in meters; `<= 0` hides the slant-range readout. */
    float slantRangeMeters = 0.0f;
    /** Steerpoint bearing relative to the aircraft heading in radians; right is positive. */
    float relativeBearingRad = 0.0f;
    /** Steerpoint azimuth in radians relative to boresight; right is positive. */
    float azimuthRad = 0.0f;
    /** Steerpoint elevation in radians relative to boresight; up is positive. */
    float elevationRad = 0.0f;
    /** Time to go to the steerpoint in seconds; `<= 0` hides the readout. */
    float timeToGoSeconds = 0.0f;
};

/**
 * @brief Landing and runway inputs expected by the HUD adapter.
 */
struct ApproachInputSample
{
    /** True when landing gear is down and CAS/landing symbology should be forced. */
    bool landingGearDown = false;
    /** True when weight-on-wheels is detected; cancels landing declutter in the interactive client. */
    bool weightOnWheels = false;
    /** True when landing/approach HUD mode is selected by avionics. */
    bool landingModeActive = false;
    /** True when landing declutter is active, e.g. cage/uncage declutter. */
    bool landingDeclutterActive = false;
    /** True when FPM is available from avionics. False enables W-steering fallback. */
    bool flightPathMarkerAvailable = true;
    /** True when runway reference values are valid. */
    bool runwayReferenceValid = false;
    /** Runway magnetic/true heading in radians as provided by the adapter. */
    float runwayHeadingRad = 0.0f;
    /** Distance to runway threshold in meters; negative means unavailable. */
    float runwayDistanceMeters = -1.0f;
    /** Runway threshold elevation in meters MSL. */
    float runwayElevationMeters = 0.0f;
};

/**
 * @brief ILS avionics inputs expected by the HUD adapter.
 *
 * Deviation signs follow the HUD command convention used by this HUD client:
 * positive localizer dots move the vertical localizer bar to the right, and
 * positive glideslope dots move the horizontal bar up. The controller clamps
 * both values before publishing generated UI commands.
 */
struct IlsInputSample
{
    /** True when the ILS receiver is powered by avionics. */
    bool powered = false;
    /** True when ILS is selected for HUD display. */
    bool selected = false;
    /** True when the ILS signal is valid. */
    bool signalValid = false;
    /** Localizer deviation in dots; finite values are clamped to the display range. */
    float localizerDeviationDots = 0.0f;
    /** Glideslope deviation in dots; finite values are clamped to the display range. */
    float glideslopeDeviationDots = 0.0f;
    /** Selected ILS course in radians. */
    float courseRad = 0.0f;
    /** True when ILS command steering is active and reliable enough to show. */
    bool commandSteeringActive = false;
};

/**
 * @brief Complete physical input sample consumed by HUD projection algorithms.
 *
 * Fill this structure once per rendered HUD frame. The HUD controller treats it
 * as a complete snapshot: do not rely on previous values being remembered.
 *
 * @pre `aircraft`, `target` and `weapon` should describe the same simulation or
 * aircraft timestamp.
 */
struct HudInputSample
{
    /** Aircraft attitude, velocity and energy state in SI units. */
    AircraftInputSample aircraft {};
    /** Current A-A target track in SI units and radians. */
    TargetInputSample target {};
    /** Resolved master-mode and weapon state. */
    WeaponInputSample weapon {};
    /** Current-aircraft-centered NED range stations; the runtime stores no projectile state. */
    GunTrajectoryInputSample gunTrajectory {};
    /** Resolved air-to-ground delivery data. */
    AirGroundInputSample airGround {};
    /** Resolved landing and runway data. */
    ApproachInputSample approach {};
    /** Resolved ILS avionics state. */
    IlsInputSample ils {};
    /** Resolved steerpoint navigation solution. */
    NavigationInputSample navigation {};
};

/** Number of labelled marks available on each moving HUD scale. */
constexpr std::size_t kHudScaleMarkCount = 5U;

/**
 * @brief One labelled mark of a moving HUD scale.
 */
struct HudScaleMark
{
    /** True when the mark is inside the scale window. */
    bool visible = false;
    /** Offset from the fixed index in HUD units, along the direction of increasing values. */
    float offset = 0.0f;
    /** Value of the mark in the display unit of its scale. */
    int value = 0;
};

/**
 * @brief Moving airspeed, altitude or heading scale read against a fixed index.
 */
struct HudMovingScale
{
    /** Shift of the regularly spaced ticks in HUD units, within one tick interval. */
    float tickOffset = 0.0f;
    /** Offset of the value zero from the fixed index in HUD units; nothing is drawn below it. */
    float zeroOffset = 0.0f;
    /** Labelled marks ordered by increasing value. */
    std::array<HudScaleMark, kHudScaleMarkCount> marks {};
};

/**
 * @brief HUD-projected attitude and flight-path cues.
 */
struct HudAttitudeFrame
{
    /** Pitch value actually displayed after inverted-attitude folding, degrees. */
    float displayPitchDegrees = 0.0f;
    /** Roll value actually displayed after inverted-attitude folding, degrees. */
    float displayRollDegrees = 0.0f;
    /** True when the source attitude is inverted beyond +/-90 degrees pitch. */
    bool inverted = false;
    /** Pitch-ladder HUD position. */
    HudVec2 ladderPosition {};
    /** Pitch-ladder rotation in degrees. */
    float ladderRotationDegrees = 0.0f;
    /** True-horizon HUD position after visible-aperture clamping. */
    HudVec2 trueHorizonPosition {};
    /** True-horizon rotation in degrees. */
    float trueHorizonRotationDegrees = 0.0f;
    /** True when the true horizon is inside the visible HUD aperture. */
    bool trueHorizonVisible = true;
    /** Edge-clamped ghost-horizon HUD position. */
    HudVec2 ghostHorizonPosition {};
    /** Ghost-horizon rotation in degrees. */
    float ghostHorizonRotationDegrees = 0.0f;
    /** True when the true horizon is outside the visible HUD aperture. */
    bool ghostHorizonVisible = false;
    /** Flight-path marker HUD position. */
    HudVec2 fpmPosition {};
    /** True when the flight-path marker was clipped to the HUD aperture. */
    bool fpmLimited = false;
    /** Bank-angle indicator HUD position. */
    HudVec2 bankAngleIndicatorPosition {};
    /** Bank-angle indicator rotation in degrees. */
    float bankAngleIndicatorRotationDegrees = 0.0f;
    /** Roll-indicator caret rotation in degrees, limited to the +/-45 degree scale. */
    float rollCaretRotationDegrees = 0.0f;
    /** True when the zenith cue should be shown. */
    bool zenithVisible = false;
    /** Zenith cue HUD position. */
    HudVec2 zenithPosition {};
    /** True when the nadir cue should be shown. */
    bool nadirVisible = false;
    /** Nadir cue HUD position. */
    HudVec2 nadirPosition {};
    /** True when recovery guidance should be shown for unusual attitude or sink rate. */
    bool levelRecoveryVisible = false;
};

/**
 * @brief HUD-projected air-data, navigation and energy cues.
 */
struct HudAirDataFrame
{
    /** True when radar altitude is considered reliable enough to show. */
    bool radarAltitudeVisible = true;
    /** Vertical-velocity caret Y position in HUD space. */
    float verticalVelocityCueY = 0.0f;
    /** True when positive energy chevron should be visible. */
    bool energyChevronUpVisible = false;
    /** True when negative energy chevron should be visible. */
    bool energyChevronDownVisible = false;
    /** Positive energy chevron HUD position. */
    HudVec2 energyChevronUpPosition {};
    /** Negative energy chevron HUD position. */
    HudVec2 energyChevronDownPosition {};
    /** True when landing gear/mode forces calibrated airspeed presentation. */
    bool forceCalibratedAirspeed = false;
    /** True when low-altitude tape spacing should be used. */
    bool fineAltitudeScale = false;
    /** Displayed speed in knots: calibrated airspeed when available, else inertial speed. */
    float displayedSpeedKts = 0.0f;
    /** True when `displayedSpeedKts` is a calibrated airspeed. */
    bool calibratedAirspeedShown = false;
    /** Airspeed scale: ticks every 10 knots, marks every 50 knots, mark values in tens of knots. */
    HudMovingScale speedScale {};
    /** Altitude scale: ticks every 100 feet (20 on approach), marks every five ticks, mark values in feet. */
    HudMovingScale altitudeScale {};
    /** Heading scale: ticks every 5 degrees, marks every 10 degrees, mark values in tens of degrees. */
    HudMovingScale headingScale {};
};

/**
 * @brief Locator line pointing from the gun bore cross toward a target outside the field of view.
 */
struct HudTargetLocator
{
    /** True when the locator line and its angle should be displayed. */
    bool visible = false;
    /** Line rotation in degrees, counter-clockwise from straight up. */
    float rotationDegrees = 0.0f;
    /** Angle between the boresight and the target in degrees. */
    float angleDegrees = 0.0f;
    /** HUD position of the angle readout. */
    HudVec2 anglePosition {};
};

/**
 * @brief Dynamic launch zone placed on its linear range scale.
 *
 * Every offset is measured in HUD units from the middle of the scale.
 */
struct HudLaunchZoneScale
{
    /** Range at the top of the scale in nautical miles; the bottom is zero. */
    float topRangeNm = 0.0f;
    /** True when the scale is expanded to 110 percent of the maximum range. */
    bool expanded = false;
    /** Offset of the maximum aerodynamic range. */
    float rmax1Offset = 0.0f;
    /** Offset of the no-escape maximum range. */
    float rmax2Offset = 0.0f;
    /** Offset of the no-escape minimum range. */
    float rmin2Offset = 0.0f;
    /** Offset of the minimum launch range. */
    float rmin1Offset = 0.0f;
    /** Offset of the current target range. */
    float targetRangeOffset = 0.0f;
};

/**
 * @brief HUD-projected A-A weapon cues.
 */
struct HudWeaponFrame
{
    /** True when A-A HUD symbology should be available. */
    bool airToAirVisible = false;
    /** True when a valid target should be displayed. */
    bool targetVisible = false;
    /** Target designator HUD position, clamped to the HUD field of view. */
    HudVec2 targetPosition {};
    /** True when the target designator was clamped to the field-of-view edge. */
    bool targetLimited = false;
    /** Missile diamond HUD position, clamped to the HUD field of view. */
    HudVec2 missileDiamondPosition {};
    /** True when the missile diamond was clamped to the field-of-view edge. */
    bool missileDiamondLimited = false;
    /** True when a geometric limit-X should overlay a field-of-view-limited diamond. */
    bool missileLimitXVisible = false;
    /** Limit-X HUD position, coincident with the clamped missile diamond. */
    HudVec2 missileLimitXPosition {};
    /** Missile diamond scale multiplier. */
    float missileDiamondScale = 1.0f;
    /** True when the missile circle should be visible. */
    bool missileCircleVisible = false;
    /** True when the dynamic launch zone should be visible. */
    bool dynamicLaunchZoneVisible = false;
    /** True when the range cue should be visible on the DLZ. */
    bool rangeCueVisible = false;
    /** Range cue HUD position on the DLZ. */
    HudVec2 rangeCuePosition {};
    /** True when break-X should be displayed because the target is too close. */
    bool breakXVisible = false;
    /** True when the attack-steering cue should be visible. */
    bool attackSteeringCueVisible = false;
    /** Attack-steering cue HUD position. */
    HudVec2 attackSteeringCuePosition {};
    /** Sanitized dynamic launch zone values for the selected weapon. */
    LaunchZone launchZone {};
    /** Selected weapon time of flight in seconds, sanitized from the input sample. */
    float selectedMissileTimeOfFlightSeconds = 0.0f;
    /** True when a launched missile status should be displayed. */
    bool missileInFlight = false;
    /** Remaining time for the newest launched missile. */
    float activeMissileTimeRemainingSeconds = 0.0f;
    /** Display phase for the newest launched missile. */
    MissileFlightPhase activeMissilePhase = MissileFlightPhase::Impact;
    /** Missile reticle center. */
    HudVec2 missileCirclePosition {};
    /** Missile reticle radius in HUD units. */
    float missileCircleRadius = 0.0f;
    /** True when the radar-guided ticks surround the missile diamond. */
    bool missileDiamondTicksVisible = false;
    /** True when the aspect caret should be displayed on the missile reticle. */
    bool targetAspectVisible = false;
    /** Aspect caret position on the missile reticle circumference. */
    HudVec2 targetAspectPosition {};
    /** Aspect caret rotation in degrees. */
    float targetAspectRotationDegrees = 0.0f;
    /** True when the 12000 foot range marks and tick should be displayed on the reticle. */
    bool shortRangeCueVisible = false;
    /** Range tick rotation in degrees; one clock hour is 1000 feet. */
    float shortRangeRotationDegrees = 0.0f;
    /** Launch zone placed on its range scale. */
    HudLaunchZoneScale launchZoneScale {};
    /** Closing speed in knots displayed next to the range caret. */
    float closureKts = 0.0f;
    /** Locator line shown instead of the target box outside the field of view. */
    HudTargetLocator targetLocator {};
};

/** Number of FEDS dots: three pairs, left then right for each pair. */
constexpr std::size_t kHudFedsDotCount = 6U;

/**
 * @brief HUD-projected gun cues for A-A EEGS and A-G strafe.
 */
struct HudGunFrame
{
    /** True when A-A gun symbology should be available. */
    bool airToAirGunVisible = false;
    /** True when the EEGS funnel should be displayed. */
    bool eegsFunnelVisible = false;
    /** Horizontal EEGS funnel scale derived from target range and wingspan. */
    float eegsFunnelScaleX = 1.0f;
    /** Vertical EEGS funnel scale derived from speed/load cues. */
    float eegsFunnelScaleY = 1.0f;
    /** Authored Gun Bore Cross reference used as the funnel's HUD-space origin. */
    HudVec2 eegsFunnelPosition {};
    /** Funnel roll/skew rotation in degrees. */
    float eegsFunnelRotationDegrees = 0.0f;
    /** Left EEGS funnel Bezier rail control points. */
    HudFunnelControlPoints eegsFunnelLeftControlPoints {};
    /** Right EEGS funnel Bezier rail control points. */
    HudFunnelControlPoints eegsFunnelRightControlPoints {};
    /** True when the multiple-reference gunsight reticle should be displayed. */
    bool mrgsVisible = false;
    /** MRGS reticle position. */
    HudVec2 mrgsPosition {};
    /** MRGS reticle rotation in degrees. */
    float mrgsRotationDegrees = 0.0f;
    /** True when FEDS should be displayed while trigger is held. */
    bool fedsVisible = false;
    /** True when a locked target designator circle should be shown. */
    bool tdCircleVisible = false;
    /** Locked target designator circle position, clamped to the HUD field of view. */
    HudVec2 tdCirclePosition {};
    /** True when the TD circle was clamped to the field-of-view edge. */
    bool tdCircleLimited = false;
    /** True when a geometric limit-X should overlay a field-of-view-limited TD circle. */
    bool tdCircleLimitXVisible = false;
    /** Limit-X HUD position, coincident with the clamped TD circle. */
    HudVec2 tdCircleLimitXPosition {};
    /** True when the 1G pipper should be displayed. */
    bool oneGPipperVisible = false;
    /** 1G pipper position. */
    HudVec2 oneGPipperPosition {};
    /** True when the max-G pipper should be displayed. */
    bool maxGPipperVisible = false;
    /** Max-G pipper position. */
    HudVec2 maxGPipperPosition {};
    /** True when the EEGS solution circle should be displayed. */
    bool solutionCircleVisible = false;
    /** EEGS solution circle position. */
    HudVec2 solutionCirclePosition {};
    /** True when the out-of-plane bar cue should be displayed. */
    bool outOfPlaneBarsVisible = false;
    /** True when the Bullets At Target Range cue should be displayed. */
    bool batrVisible = false;
    /** BATR cue position. */
    HudVec2 batrPosition {};
    /** True when A-G strafe symbology should be available. */
    bool strafeVisible = false;
    /** A-G strafe pipper position, clamped to the HUD field of view. */
    HudVec2 strafePipperPosition {};
    /** True when the strafe pipper was clamped to the field-of-view edge. */
    bool strafePipperLimited = false;
    /** True when strafe in-range cue should be displayed. */
    bool strafeInRangeCueVisible = false;
    /** Bullet-track end position. */
    HudVec2 bulletTrackEndPosition {};
    /** Target/slant range for gun cues in feet. */
    float targetRangeFeet = 0.0f;
    /** A-G strafe slant range in feet. */
    float strafeSlantRangeFeet = 0.0f;
    /** FEDS dots on the funnel rails, relative to `eegsFunnelPosition`; left then right for each pair. */
    std::array<HudVec2, kHudFedsDotCount> fedsPositions {};
    /** Remaining target range arc in degrees; it unwinds from 360 below 12000 feet. */
    float tdRangeArcDegrees = 360.0f;
    /** Bullet-track start position at the gun bore cross. */
    HudVec2 bulletTrackStartPosition {};
};

/**
 * @brief HUD-projected A-G CCIP cues.
 */
struct HudAirGroundFrame
{
    /** True when CCIP symbology should be displayed. */
    bool ccipVisible = false;
    /** CCIP pipper HUD position, clamped to the HUD field of view. */
    HudVec2 ccipPipperPosition {};
    /** True when the CCIP pipper was clamped to the field-of-view edge. */
    bool ccipPipperLimited = false;
    /** True when a limit-X should overlay a field-of-view-limited CCIP pipper. */
    bool ccipLimitXVisible = false;
    /** Limit-X HUD position, coincident with the clamped CCIP pipper. */
    HudVec2 ccipLimitXPosition {};
    /** Bomb-fall-line X position in HUD space. */
    float bombFallLineX = 0.0f;
    /** True when CCIP solution cue should be displayed. */
    bool solutionCueVisible = false;
    /** CCIP solution cue position, clamped to the HUD field of view. */
    HudVec2 solutionCuePosition {};
    /** True when the CCIP solution cue was clamped to the field-of-view edge. */
    bool solutionCueLimited = false;
    /** True when pull-up anticipation cue should be displayed. */
    bool pullupAnticipationCueVisible = false;
    /** Pull-up anticipation cue position, clamped to the HUD field of view. */
    HudVec2 pullupAnticipationCuePosition {};
    /** True when the pull-up anticipation cue was clamped to the field-of-view edge. */
    bool pullupAnticipationCueLimited = false;
    /** CCIP slant range in feet. */
    float slantRangeFeet = 0.0f;
    /** CCIP time to release in seconds. */
    float timeToReleaseSeconds = 0.0f;
    /** Time to go in seconds. */
    float timeToGoSeconds = 0.0f;
    /** Bomb-fall-line start position, at the flight path marker. */
    HudVec2 bombFallLineStart {};
    /** Bomb-fall-line end position, at the pipper circle. */
    HudVec2 bombFallLineEnd {};
    /** True when CCRP symbology should be displayed. */
    bool ccrpVisible = false;
    /** True when the CCRP target box should be displayed. */
    bool ccrpTargetVisible = false;
    /** CCRP target box position. */
    HudVec2 ccrpTargetPosition {};
    /** Upper end of the azimuth steering line. */
    HudVec2 steeringLineTop {};
    /** Lower end of the azimuth steering line. */
    HudVec2 steeringLineBottom {};
    /** Rotation in degrees that keeps the release cue parallel to the horizon. */
    float steeringRotationDegrees = 0.0f;
    /** True during the last ten seconds before release. */
    bool releaseCueVisible = false;
    /** Release cue position; it reaches the flight path marker at release. */
    HudVec2 releaseCuePosition {};
    /** Locator line shown instead of the target box outside the field of view. */
    HudTargetLocator targetLocator {};
};

/**
 * @brief HUD-projected steerpoint cues.
 */
struct HudNavigationFrame
{
    /** True when the steerpoint diamond should be displayed. */
    bool steerpointVisible = false;
    /** Steerpoint diamond position, clamped to the HUD field of view. */
    HudVec2 steerpointPosition {};
    /** True when the steerpoint is outside the field of view; a limit-X marks it. */
    bool steerpointLimited = false;
    /** True when the great-circle steering cue should be displayed. */
    bool greatCircleCueVisible = false;
    /** Great-circle steering cue position. */
    HudVec2 greatCircleCuePosition {};
    /** Great-circle steering cue rotation in degrees; its line points to the relative bearing. */
    float greatCircleCueRotationDegrees = 0.0f;
};

/**
 * @brief HUD-projected landing and approach cues.
 */
struct HudApproachFrame
{
    /** True when landing presentation is active. */
    bool landingVisible = false;
    /** True when calibrated airspeed presentation is forced. */
    bool forceCalibratedAirspeed = false;
    /** True when altitude tape should use fine low-altitude spacing. */
    bool fineAltitudeScale = false;
    /** True when the -2.5 degree pitch line should be shown. */
    bool minusTwoPointFivePitchLineVisible = false;
    /** -2.5 degree pitch line HUD position. */
    HudVec2 minusTwoPointFivePitchLinePosition {};
    /** True when approach declutter masks selected cues. */
    bool declutterActive = false;
    /** True when roll indicator remains visible. */
    bool rollIndicatorVisible = true;
    /** True when heading tape is shifted upward, for landing and for air-to-ground delivery. */
    bool headingTapeShiftedUp = false;
    /** True when the angle-of-attack bracket should be displayed, with the landing gear down. */
    bool angleOfAttackBracketVisible = false;
    /** Angle-of-attack bracket position; its middle is 13 degrees below boresight. */
    HudVec2 angleOfAttackBracketPosition {};
};

/**
 * @brief HUD-projected ILS cues.
 */
struct HudIlsFrame
{
    /** True when localizer and glideslope bars should be shown. */
    bool barsVisible = false;
    /** Clamped localizer deviation in dots. */
    float localizerDeviationDots = 0.0f;
    /** Clamped glideslope deviation in dots. */
    float glideslopeDeviationDots = 0.0f;
    /** Localizer bar HUD position; zero deviation is centered on the flight path marker. */
    HudVec2 localizerBarPosition {};
    /** Glideslope bar HUD position; zero deviation is centered on the flight path marker. */
    HudVec2 glideslopeBarPosition {};
    /** True when ILS command-steering cue should be shown. */
    bool commandSteeringVisible = false;
    /** ILS command-steering cue HUD position. */
    HudVec2 commandSteeringPosition {};
    /** True when W-steering fallback should be shown below the boresight cross. */
    bool wSteeringVisible = false;
    /** W-steering cue HUD position. */
    HudVec2 wSteeringPosition {};
};

/**
 * @brief Complete HUD frame produced from one physical input sample.
 */
struct HudFrame
{
    /** Attitude, horizon and flight-path projection. */
    HudAttitudeFrame attitude {};
    /** Air-data, altitude and energy projection. */
    HudAirDataFrame airData {};
    /** A-A weapon and target projection. */
    HudWeaponFrame weapon {};
    /** A-A and A-G gun projection. */
    HudGunFrame gun {};
    /** A-G CCIP projection. */
    HudAirGroundFrame airGround {};
    /** Landing and approach projection. */
    HudApproachFrame approach {};
    /** ILS bars and command-steering projection. */
    HudIlsFrame ils {};
    /** Steerpoint projection. */
    HudNavigationFrame navigation {};
};
/** @} */
} // namespace hud
