/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief Construction of the frozen HUD showcase samples.
 */

#include "hud_main/HudDemoScenes.h"

#include "hud_main/GunProjectileSimulation.h"
#include "hud_main/HudPhysics.h"
#include "hud_main/HudSimulation.h"

#include <cmath>

namespace hud_main
{
namespace
{
using hud::HudGunMode;
using hud::HudInputSample;
using hud::HudMasterMode;
using hud::HudWeaponMode;

constexpr double kDegreesToRadians = 0.017453292519943295;
constexpr double kRadiansToDegrees = 57.29577951308232;
constexpr float kFeetToMeters = 0.3048f;
constexpr float kNauticalMileToMeters = 1852.0f;
constexpr float kGravityMps2 = 9.80665f;
constexpr float kSceneElapsedSeconds = 10.0f;
constexpr float kTerrainElevationMeters = 300.0f;
constexpr int kGunRounds = 510;
constexpr float kTargetWingspanMeters = 10.668f;
constexpr float kStrafeInRangeFeet = 12000.0f;

/** ISA troposphere, sufficient for every scene altitude. */
constexpr float kSeaLevelTemperatureKelvin = 288.15f;
constexpr float kSeaLevelPressureHpa = 1013.25f;
constexpr float kTemperatureLapseKelvinPerMeter = 0.0065f;
constexpr float kPressureLapsePerMeter = 2.25577e-5f;
constexpr float kPressureExponent = 5.25588f;

/** Angle-of-attack reference: 3 degrees at 1 g at the navigation condition (15000 ft, Mach 0.70). */
constexpr float kReferenceAngleOfAttackDegrees = 3.0f;
constexpr float kReferenceAltitudeFeet = 15000.0f;
constexpr float kReferenceMach = 0.70f;
/** Gear and flaps down; kept below the runtime flight-path-marker limit. */
constexpr double kApproachAngleOfAttackDegrees = 6.0;

/** Ratios of the pipper depression used by the simulation for the CCIP cues. */
constexpr float kSolutionCueDepressionRatio = 0.52f;
constexpr float kPullupCueDepressionRatio = 0.24f;
/** Radio altitude below which the simulation shows the pull-up anticipation cue. */
constexpr float kPullupCueCeilingMeters = 900.0f;
/** Display choice keeping the strafe pipper clear of the gun cross. */
constexpr double kStrafePipperDepressionRad = 4.0 * kDegreesToRadians;
/** Range of the missile shot relative to the no-escape maximum: just outside it, so nothing blinks. */
constexpr float kMissileRangeOverRmax2 = 1.12f;

/** ILS beam and full-scale convention of the simulation. */
constexpr double kGlidePathDegrees = 3.0;
constexpr double kIlsDegreesPerDot = 2.5;

/** @brief Flight condition from which a coherent aircraft state is derived. */
struct FlightCondition
{
    float altitudeFeet = kReferenceAltitudeFeet;
    float mach = kReferenceMach;
    double headingDegrees = 47.0;
    double flightPathDegrees = 0.0;
    double rollDegrees = 0.0;
    double angleOfAttackDegrees = kReferenceAngleOfAttackDegrees;
    float normalLoadFactor = 1.0f;
};

/** @brief Air target described relative to the aircraft nose. */
struct TargetGeometry
{
    float rangeNm = 5.0f;
    double azimuthDegrees = 0.0;
    double elevationDegrees = 0.0;
    /** Signed aspect: 180 is nose-on, positive is right aspect. */
    double aspectDegrees = 160.0;
    float targetSpeedMps = 230.0f;
};

/** @brief Direction and length of a NED vector seen from the nose. */
struct BodySight
{
    float azimuthRad = 0.0f;
    float depressionRad = 0.0f;
    float rangeMeters = 0.0f;
};

float IsaTemperatureKelvin(const float altitudeMeters) noexcept
{
    return kSeaLevelTemperatureKelvin - kTemperatureLapseKelvinPerMeter * altitudeMeters;
}

float IsaPressureHpa(const float altitudeMeters) noexcept
{
    return kSeaLevelPressureHpa * std::pow(1.0f - kPressureLapsePerMeter * altitudeMeters, kPressureExponent);
}

// Lift balance: the angle of attack grows with the load factor and shrinks with
// the dynamic pressure, proportional to static pressure times Mach squared.
double AngleOfAttackDegrees(const float loadFactor, const float altitudeFeet, const float mach) noexcept
{
    const float referencePressure =
        IsaPressureHpa(kReferenceAltitudeFeet * kFeetToMeters) * kReferenceMach * kReferenceMach;
    const float pressure = IsaPressureHpa(altitudeFeet * kFeetToMeters) * mach * mach;
    return kReferenceAngleOfAttackDegrees * loadFactor * referencePressure / pressure;
}

// Condition whose load factor is the one of a steady path: cos(gamma) / cos(bank).
FlightCondition SteadyCondition(const float altitudeFeet,
                                const float mach,
                                const double headingDegrees,
                                const double flightPathDegrees,
                                const double rollDegrees) noexcept
{
    FlightCondition condition;
    condition.altitudeFeet = altitudeFeet;
    condition.mach = mach;
    condition.headingDegrees = headingDegrees;
    condition.flightPathDegrees = flightPathDegrees;
    condition.rollDegrees = rollDegrees;
    condition.normalLoadFactor = static_cast<float>(
        std::cos(flightPathDegrees * kDegreesToRadians) / std::cos(rollDegrees * kDegreesToRadians));
    condition.angleOfAttackDegrees = AngleOfAttackDegrees(condition.normalLoadFactor, altitudeFeet, mach);
    return condition;
}

// Aerospace 3-2-1 rotation of a body vector (forward, right, down) into NED.
Vec3d BodyToNed(const HudInputSample& sample, const Vec3d& body) noexcept
{
    const double cy = std::cos(sample.aircraft.yawRad);
    const double sy = std::sin(sample.aircraft.yawRad);
    const double cp = std::cos(sample.aircraft.pitchRad);
    const double sp = std::sin(sample.aircraft.pitchRad);
    const double cr = std::cos(sample.aircraft.rollRad);
    const double sr = std::sin(sample.aircraft.rollRad);
    return Vec3d {
        cy * cp * body.x + (cy * sp * sr - sy * cr) * body.y + (cy * sp * cr + sy * sr) * body.z,
        sy * cp * body.x + (sy * sp * sr + cy * cr) * body.y + (sy * sp * cr - cy * sr) * body.z,
        -sp * body.x + cp * sr * body.y + cp * cr * body.z};
}

double Dot(const Vec3d& left, const Vec3d& right) noexcept
{
    return left.x * right.x + left.y * right.y + left.z * right.z;
}

BodySight SightFromNose(const HudInputSample& sample, const Vec3d& relativeNed) noexcept
{
    // Projecting on the body axes expressed in NED inverts the rotation.
    const double forward = Dot(BodyToNed(sample, Vec3d {1.0, 0.0, 0.0}), relativeNed);
    const double right = Dot(BodyToNed(sample, Vec3d {0.0, 1.0, 0.0}), relativeNed);
    const double down = Dot(BodyToNed(sample, Vec3d {0.0, 0.0, 1.0}), relativeNed);
    BodySight sight;
    sight.azimuthRad = static_cast<float>(std::atan2(right, forward));
    sight.depressionRad = static_cast<float>(std::atan2(down, std::hypot(forward, right)));
    sight.rangeMeters = static_cast<float>(std::sqrt(Dot(relativeNed, relativeNed)));
    return sight;
}

// Fills the aircraft state: zero sideslip, so the velocity lies in the body
// symmetry plane, `angleOfAttack` below the nose, and follows `flightPath`.
void ApplyFlightCondition(HudInputSample& sample, const FlightCondition& condition) noexcept
{
    const float altitudeMeters = condition.altitudeFeet * kFeetToMeters;
    const float trueAirspeedMps =
        condition.mach * ComputeSpeedOfSoundMps(IsaTemperatureKelvin(altitudeMeters));
    const double alpha = condition.angleOfAttackDegrees * kDegreesToRadians;
    const double gamma = condition.flightPathDegrees * kDegreesToRadians;
    const double roll = condition.rollDegrees * kDegreesToRadians;
    // sin(gamma) = sin(pitch) cos(alpha) - cos(pitch) cos(roll) sin(alpha), solved for pitch.
    const double pitchAxis = std::cos(alpha);
    const double liftAxis = std::cos(roll) * std::sin(alpha);
    const double pitch = std::atan2(liftAxis, pitchAxis) +
                         std::asin(std::sin(gamma) / std::hypot(pitchAxis, liftAxis));

    hud::AircraftInputSample& aircraft = sample.aircraft;
    aircraft.elapsedSeconds = kSceneElapsedSeconds;
    aircraft.yawRad = static_cast<float>(condition.headingDegrees * kDegreesToRadians);
    aircraft.headingRad = aircraft.yawRad;
    aircraft.pitchRad = static_cast<float>(pitch);
    aircraft.rollRad = static_cast<float>(roll);
    const Vec3d velocity = BodyToNed(
        sample,
        Vec3d {static_cast<double>(trueAirspeedMps) * std::cos(alpha), 0.0,
               static_cast<double>(trueAirspeedMps) * std::sin(alpha)});
    aircraft.northSpeedMps = static_cast<float>(velocity.x);
    aircraft.eastSpeedMps = static_cast<float>(velocity.y);
    aircraft.downSpeedMps = static_cast<float>(velocity.z);
    aircraft.altitudeMeters = altitudeMeters;
    aircraft.radioAltitudeMeters = ComputeRadioAltitudeMeters(altitudeMeters, kTerrainElevationMeters);
    aircraft.mach = condition.mach;
    aircraft.normalLoadFactor = condition.normalLoadFactor;
    aircraft.throttleRatio = 0.62f;
}

void ApplyStores(HudInputSample& sample, const MissileType missile)
{
    const MissileInventory inventory;
    hud::WeaponInputSample& weapon = sample.weapon;
    weapon.selectedWeaponLabel = MissileLabel(missile);
    weapon.selectedWeaponMnemonic = MissileMnemonic(missile);
    weapon.selectedWeaponQuantity = missile == MissileType::Aim120C ? inventory.aim120c : inventory.aim9m;
    weapon.missileDiamondScale = MissileDiamondScale(missile);
    weapon.gunRoundsRemaining = kGunRounds;
    weapon.targetWingspanMeters = kTargetWingspanMeters;
    weapon.strafeInRangeFeet = kStrafeInRangeFeet;
}

void SelectMode(HudInputSample& sample,
                const HudMasterMode masterMode,
                const HudWeaponMode weaponMode,
                const HudGunMode gunMode) noexcept
{
    sample.weapon.masterMode = masterMode;
    sample.weapon.weaponMode = weaponMode;
    sample.weapon.gunMode = gunMode;
    sample.weapon.masterArm = masterMode == HudMasterMode::AirToAir || masterMode == HudMasterMode::AirToGround;
}

// Publishes the air target and the matching launch zone and time of flight.
void ApplyTarget(HudInputSample& sample, const TargetGeometry& geometry, const MissileType missile)
{
    const double azimuth = geometry.azimuthDegrees * kDegreesToRadians;
    const double elevation = geometry.elevationDegrees * kDegreesToRadians;
    const double aspect = geometry.aspectDegrees * kDegreesToRadians;
    const Vec3d sightNed = BodyToNed(
        sample,
        Vec3d {std::cos(elevation) * std::cos(azimuth),
               std::cos(elevation) * std::sin(azimuth),
               -std::sin(elevation)});
    const Vec3d velocityNed {
        sample.aircraft.northSpeedMps, sample.aircraft.eastSpeedMps, sample.aircraft.downSpeedMps};

    hud::TargetInputSample& target = sample.target;
    target.valid = true;
    target.rangeMeters = geometry.rangeNm * kNauticalMileToMeters;
    target.azimuthRad = static_cast<float>(azimuth);
    target.elevationRad = static_cast<float>(elevation);
    target.aspectRad = static_cast<float>(aspect);
    // Own speed along the line of sight plus the target speed toward the aircraft.
    target.closingSpeedMps =
        static_cast<float>(Dot(velocityNed, sightNed) - static_cast<double>(geometry.targetSpeedMps) * std::cos(aspect));
    target.altitudeMeters =
        sample.aircraft.altitudeMeters - static_cast<float>(sightNed.z) * target.rangeMeters;

    sample.weapon.launchZone = ComputeLaunchZone(sample.aircraft, target, missile);
    sample.weapon.selectedMissileTimeOfFlightSeconds =
        ComputeMissileTimeOfFlight(sample.aircraft, target, missile);
}

void ApplyGunTrajectory(HudInputSample& sample) noexcept
{
    GunLaunchState launch;
    launch.positionNedMeters = Vec3d {0.0, 0.0, -static_cast<double>(sample.aircraft.altitudeMeters)};
    launch.groundVelocityNedMps = Vec3d {
        sample.aircraft.northSpeedMps, sample.aircraft.eastSpeedMps, sample.aircraft.downSpeedMps};
    launch.yawRad = sample.aircraft.yawRad;
    launch.pitchRad = sample.aircraft.pitchRad;
    launch.rollRad = sample.aircraft.rollRad;
    EnvironmentControls atmosphere;
    atmosphere.pressureHpa = IsaPressureHpa(sample.aircraft.altitudeMeters);
    atmosphere.outsideAirTemperatureKelvin = IsaTemperatureKelvin(sample.aircraft.altitudeMeters);
    GunProjectileSimulation projectiles;
    projectiles.Reset(launch, atmosphere);
    sample.gunTrajectory = projectiles.BuildSnapshot(launch.positionNedMeters);
}

void BuildNavigation(HudInputSample& sample, const double rollDegrees)
{
    ApplyFlightCondition(
        sample,
        SteadyCondition(kReferenceAltitudeFeet, kReferenceMach, 47.0, 0.0, rollDegrees));
    ApplyStores(sample, MissileType::Aim120C);
    SelectMode(sample, HudMasterMode::Nav, HudWeaponMode::None, HudGunMode::None);
}

// The launch zone does not depend on range, so it can place the shot outside the no-escape zone.
void BuildMissileShot(HudInputSample& sample, TargetGeometry geometry)
{
    ApplyFlightCondition(sample, SteadyCondition(20000.0f, 0.85f, 147.0, 2.0, -15.0));
    ApplyStores(sample, MissileType::Aim120C);
    SelectMode(sample, HudMasterMode::AirToAir, HudWeaponMode::AirToAirMissile, HudGunMode::None);
    ApplyTarget(sample, geometry, MissileType::Aim120C);
    geometry.rangeNm = sample.weapon.launchZone.rmax2Nm * kMissileRangeOverRmax2;
    ApplyTarget(sample, geometry, MissileType::Aim120C);
    sample.weapon.targetLocked = true;
}

void BuildMissileAttack(HudInputSample& sample)
{
    TargetGeometry geometry;
    geometry.azimuthDegrees = 4.0;
    geometry.elevationDegrees = -3.0;
    geometry.aspectDegrees = -120.0;
    BuildMissileShot(sample, geometry);
}

void BuildTargetOutsideFov(HudInputSample& sample)
{
    TargetGeometry geometry;
    geometry.azimuthDegrees = -48.0;
    geometry.elevationDegrees = 9.0;
    BuildMissileShot(sample, geometry);
}

// Momentary 3 g turn: the load factor exceeds the one of a steady turn at this bank.
// The projectile history is the one of straight flight, so the funnel shows no turn lead.
void BuildGunFunnel(HudInputSample& sample)
{
    FlightCondition condition;
    condition.mach = 0.85f;
    condition.headingDegrees = 147.0;
    condition.rollDegrees = 40.0;
    condition.normalLoadFactor = 3.0f;
    condition.angleOfAttackDegrees =
        AngleOfAttackDegrees(condition.normalLoadFactor, condition.altitudeFeet, condition.mach);
    ApplyFlightCondition(sample, condition);
    ApplyStores(sample, MissileType::Aim9M);
    SelectMode(sample, HudMasterMode::AirToAir, HudWeaponMode::AirToAirGun, HudGunMode::Eegs);
    ApplyGunTrajectory(sample);
}

void BuildGunLocked(HudInputSample& sample)
{
    BuildGunFunnel(sample);
    TargetGeometry geometry;
    geometry.rangeNm = 0.35f;
    geometry.azimuthDegrees = 2.0;
    geometry.elevationDegrees = -5.0;
    geometry.aspectDegrees = 40.0;
    ApplyTarget(sample, geometry, MissileType::Aim9M);
    sample.weapon.targetLocked = true;
}

void BuildCcip(HudInputSample& sample)
{
    ApplyFlightCondition(sample, SteadyCondition(3870.0f, 0.70f, 23.0, -18.0, 0.0));
    ApplyStores(sample, MissileType::Aim9M);
    SelectMode(sample, HudMasterMode::AirToGround, HudWeaponMode::AirToGroundCcip, HudGunMode::None);

    // Drag-free impact point of a store released now.
    const float heightMeters = sample.aircraft.radioAltitudeMeters;
    const float downSpeedMps = sample.aircraft.downSpeedMps;
    const float fallSeconds =
        (std::sqrt(downSpeedMps * downSpeedMps + 2.0f * kGravityMps2 * heightMeters) - downSpeedMps) /
        kGravityMps2;
    const BodySight impact = SightFromNose(
        sample,
        Vec3d {sample.aircraft.northSpeedMps * fallSeconds,
               sample.aircraft.eastSpeedMps * fallSeconds,
               heightMeters});

    hud::AirGroundInputSample& airGround = sample.airGround;
    airGround.valid = true;
    airGround.slantRangeMeters = impact.rangeMeters;
    airGround.pipperAzimuthRad = impact.azimuthRad;
    airGround.pipperDepressionRad = impact.depressionRad;
    airGround.fallLineAzimuthRad = impact.azimuthRad;
    airGround.solutionCueValid = true;
    airGround.solutionCueDepressionRad = impact.depressionRad * kSolutionCueDepressionRatio;
    airGround.pullupAnticipationCueValid = heightMeters < kPullupCueCeilingMeters;
    airGround.pullupAnticipationCueDepressionRad = impact.depressionRad * kPullupCueDepressionRatio;
    airGround.timeToReleaseSeconds = impact.rangeMeters /
        std::hypot(sample.aircraft.northSpeedMps, sample.aircraft.eastSpeedMps, sample.aircraft.downSpeedMps);
}

void BuildStrafe(HudInputSample& sample)
{
    ApplyFlightCondition(sample, SteadyCondition(2950.0f, 0.65f, 23.0, -10.0, 0.0));
    ApplyStores(sample, MissileType::Aim9M);
    SelectMode(sample, HudMasterMode::AirToGround, HudWeaponMode::AirToGroundStrafe, HudGunMode::Strafe);

    // The pipper ray meets the flat ground: slant range = height / sin(dive of the ray).
    const double rayDiveRad = kStrafePipperDepressionRad - static_cast<double>(sample.aircraft.pitchRad);
    hud::AirGroundInputSample& airGround = sample.airGround;
    airGround.valid = true;
    airGround.slantRangeMeters =
        static_cast<float>(static_cast<double>(sample.aircraft.radioAltitudeMeters) / std::sin(rayDiveRad));
    airGround.pipperDepressionRad = static_cast<float>(kStrafePipperDepressionRad);
}

// Deviations are angles to the threshold against the runway course and the 3 degree
// beam, with the scale of the simulation and the signs of `hud::IlsInputSample`:
// positive moves the localizer bar right and the glideslope bar up.
void ApplyIlsDeviations(HudInputSample& sample,
                        const double alongCourseMeters,
                        const double rightOfAircraftMeters) noexcept
{
    const double bearingErrorDegrees =
        std::atan2(rightOfAircraftMeters, alongCourseMeters) * kRadiansToDegrees;
    const double beamErrorDegrees = kGlidePathDegrees -
        std::atan2(sample.aircraft.radioAltitudeMeters, alongCourseMeters) * kRadiansToDegrees;
    sample.ils.localizerDeviationDots = static_cast<float>(bearingErrorDegrees / kIlsDegreesPerDot);
    sample.ils.glideslopeDeviationDots = static_cast<float>(beamErrorDegrees / kIlsDegreesPerDot);
}

void BuildIls(HudInputSample& sample, const bool signalValid)
{
    constexpr double kRunwayCourseDegrees = 90.0;
    constexpr double kThresholdAlongMeters = 4300.0;
    constexpr double kThresholdRightMeters = 150.0;

    FlightCondition condition;
    condition.altitudeFeet = 2100.0f;
    condition.mach = 0.23f;
    // Two degrees right of the course, closing on the centreline.
    condition.headingDegrees = kRunwayCourseDegrees + 2.0;
    condition.flightPathDegrees = -kGlidePathDegrees;
    condition.angleOfAttackDegrees = kApproachAngleOfAttackDegrees;
    condition.normalLoadFactor = static_cast<float>(std::cos(kGlidePathDegrees * kDegreesToRadians));
    ApplyFlightCondition(sample, condition);
    ApplyStores(sample, MissileType::Aim9M);
    SelectMode(sample, HudMasterMode::Landing, HudWeaponMode::None, HudGunMode::None);

    sample.approach.landingGearDown = true;
    sample.approach.landingModeActive = true;
    sample.approach.runwayReferenceValid = true;
    sample.approach.runwayHeadingRad = static_cast<float>(kRunwayCourseDegrees * kDegreesToRadians);
    sample.approach.runwayDistanceMeters =
        static_cast<float>(std::hypot(kThresholdAlongMeters, kThresholdRightMeters));
    sample.approach.runwayElevationMeters = kTerrainElevationMeters;

    sample.ils.powered = true;
    sample.ils.selected = true;
    sample.ils.signalValid = signalValid;
    if (signalValid)
    {
        ApplyIlsDeviations(sample, kThresholdAlongMeters, kThresholdRightMeters);
        sample.ils.courseRad = sample.approach.runwayHeadingRad;
        sample.ils.commandSteeringActive = true;
    }
}
} // namespace

const char* HudDemoSceneLabel(const HudDemoScene scene) noexcept
{
    switch (scene)
    {
    case HudDemoScene::Navigation:
        return "Navigation";
    case HudDemoScene::BankedTurn:
        return "Banked turn";
    case HudDemoScene::MissileAttack:
        return "Missile attack";
    case HudDemoScene::TargetOutsideFov:
        return "Target off HUD";
    case HudDemoScene::GunFunnel:
        return "EEGS funnel";
    case HudDemoScene::GunLocked:
        return "EEGS locked";
    case HudDemoScene::Ccip:
        return "CCIP";
    case HudDemoScene::Strafe:
        return "Strafe";
    case HudDemoScene::IlsApproach:
        return "ILS approach";
    case HudDemoScene::IlsNoSignal:
        return "ILS no signal";
    }

    return "Navigation";
}

hud::HudInputSample BuildHudDemoScene(const HudDemoScene scene)
{
    HudInputSample sample;
    switch (scene)
    {
    case HudDemoScene::Navigation:
        BuildNavigation(sample, 0.0);
        break;
    case HudDemoScene::BankedTurn:
        BuildNavigation(sample, 30.0);
        break;
    case HudDemoScene::MissileAttack:
        BuildMissileAttack(sample);
        break;
    case HudDemoScene::TargetOutsideFov:
        BuildTargetOutsideFov(sample);
        break;
    case HudDemoScene::GunFunnel:
        BuildGunFunnel(sample);
        break;
    case HudDemoScene::GunLocked:
        BuildGunLocked(sample);
        break;
    case HudDemoScene::Ccip:
        BuildCcip(sample);
        break;
    case HudDemoScene::Strafe:
        BuildStrafe(sample);
        break;
    case HudDemoScene::IlsApproach:
        BuildIls(sample, true);
        break;
    case HudDemoScene::IlsNoSignal:
        BuildIls(sample, false);
        break;
    }

    return sample;
}
} // namespace hud_main
