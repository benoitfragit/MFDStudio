/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief Scripted demonstration scenes of the HUD client.
 */

#include "hud_main/HudShowcase.h"

#include "hud_main/GunProjectileSimulation.h"
#include "hud_main/HudSimulation.h"
#include "hud_main/HudSimulationTime.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace hud_main
{
namespace
{
constexpr float kTwoPi = 6.28318530717958647692f;
constexpr float kDegreesToRadians = 0.017453292519943295f;
constexpr float kFeetToMeters = 0.3048f;
constexpr float kKnotsToMetersPerSecond = 0.514444444f;
constexpr float kNauticalMileToMeters = 1852.0f;
constexpr float kSpeedOfSoundMps = 325.0f;
/** Angle of attack of the level CCRP delivery, also needed to place its steering line. */
constexpr float kCcrpAngleOfAttackDegrees = 2.4f;
constexpr float kFighterWingspanMeters = 35.0f * kFeetToMeters;
constexpr float kGravityMps2 = 9.80665f;

/** Turn history replayed by the gun scenes; it covers the 1.5-second projectile history. */
constexpr std::size_t kGunTurnHistoryTicks = 76U;

/** Flight condition of one scene, in the units a pilot would quote. */
struct FlightCondition
{
    float headingDegrees = 0.0f;
    float pitchDegrees = 0.0f;
    float rollDegrees = 0.0f;
    float angleOfAttackDegrees = 0.0f;
    float trueAirspeedKts = 0.0f;
    float calibratedAirspeedKts = 0.0f;
    float altitudeFeet = 0.0f;
    float radarAltitudeFeet = 0.0f;
    float loadFactor = 1.0f;
    float maximumLoadFactor = 1.0f;
};

/** Smooth motion phase in [-1, 1]; zero at the start and at the end of each loop. */
float LoopWave(const float elapsedSeconds) noexcept
{
    return std::sin(elapsedSeconds / kShowcaseLoopSeconds * kTwoPi);
}

/** Smooth approach phase in [0, 1]; zero at the start and at the end of each loop. */
float LoopApproach(const float elapsedSeconds) noexcept
{
    return 0.5f - 0.5f * std::cos(elapsedSeconds / kShowcaseLoopSeconds * kTwoPi);
}

/**
 * Velocity resulting from an angle of attack without sideslip, in the NED frame:
 * it lies in the aircraft symmetry plane, below the nose.
 */
Vec3d VelocityNedMps(const FlightCondition& condition) noexcept
{
    const float angleOfAttack = condition.angleOfAttackDegrees * kDegreesToRadians;
    const float speedMps = condition.trueAirspeedKts * kKnotsToMetersPerSecond;
    const Quaterniond attitude = QuaternionFromEuler321(EulerAnglesRad {
        condition.headingDegrees * kDegreesToRadians,
        condition.pitchDegrees * kDegreesToRadians,
        condition.rollDegrees * kDegreesToRadians});
    return RotateBodyToNed(
        attitude, Vec3d {speedMps * std::cos(angleOfAttack), 0.0, speedMps * std::sin(angleOfAttack)});
}

/** Writes the attitude, the velocity and the air data of one flight condition. */
void ApplyFlightCondition(hud::HudInputSample& sample, const FlightCondition& condition) noexcept
{
    const Vec3d velocityNedMps = VelocityNedMps(condition);
    hud::AircraftInputSample& aircraft = sample.aircraft;
    aircraft.yawRad = condition.headingDegrees * kDegreesToRadians;
    aircraft.pitchRad = condition.pitchDegrees * kDegreesToRadians;
    aircraft.rollRad = condition.rollDegrees * kDegreesToRadians;
    aircraft.headingRad = aircraft.yawRad;
    aircraft.northSpeedMps = static_cast<float>(velocityNedMps.x);
    aircraft.eastSpeedMps = static_cast<float>(velocityNedMps.y);
    aircraft.downSpeedMps = static_cast<float>(velocityNedMps.z);
    aircraft.altitudeMeters = condition.altitudeFeet * kFeetToMeters;
    aircraft.radioAltitudeMeters = condition.radarAltitudeFeet * kFeetToMeters;
    aircraft.mach = condition.trueAirspeedKts * kKnotsToMetersPerSecond / kSpeedOfSoundMps;
    aircraft.normalLoadFactor = condition.loadFactor;
    aircraft.throttleRatio = 0.7f;
    aircraft.calibratedAirspeedMps = condition.calibratedAirspeedKts * kKnotsToMetersPerSecond;
    aircraft.maximumNormalLoadFactor = condition.maximumLoadFactor;
}

/** Steerpoint on the ground, described as the pilot sees it on a map. */
struct SteerpointCondition
{
    int number = 1;
    float distanceNm = 0.0f;
    float relativeBearingDegrees = 0.0f;
    float timeToGoSeconds = 0.0f;
};

/** Writes the steerpoint facts; the line of sight follows from the attitude and the height above ground. */
void ApplySteerpoint(hud::HudInputSample& sample, const SteerpointCondition& condition) noexcept
{
    const hud::AircraftInputSample& aircraft = sample.aircraft;
    const double distanceMeters = static_cast<double>(condition.distanceNm * kNauticalMileToMeters);
    const double relativeBearing = static_cast<double>(condition.relativeBearingDegrees * kDegreesToRadians);
    const double bearing = static_cast<double>(aircraft.headingRad) + relativeBearing;
    const Vec3d lineOfSightNed {
        distanceMeters * std::cos(bearing), distanceMeters * std::sin(bearing), aircraft.radioAltitudeMeters};
    const Quaterniond attitude =
        QuaternionFromEuler321(EulerAnglesRad {aircraft.yawRad, aircraft.pitchRad, aircraft.rollRad});
    const Vec3d lineOfSightBody = RotateNedToBody(attitude, lineOfSightNed);

    hud::NavigationInputSample& navigation = sample.navigation;
    navigation.steerpointValid = true;
    navigation.steerpointNumber = condition.number;
    navigation.distanceMeters = static_cast<float>(distanceMeters);
    navigation.slantRangeMeters = static_cast<float>(VectorLength(lineOfSightNed));
    navigation.relativeBearingRad = static_cast<float>(relativeBearing);
    navigation.azimuthRad = static_cast<float>(std::atan2(lineOfSightBody.y, lineOfSightBody.x));
    navigation.elevationRad = static_cast<float>(
        std::atan2(-lineOfSightBody.z, std::hypot(lineOfSightBody.x, lineOfSightBody.y)));
    navigation.timeToGoSeconds = condition.timeToGoSeconds;
}

void ApplyAirTarget(hud::HudInputSample& sample,
                    const float rangeNm,
                    const float closureKts,
                    const float aspectDegrees,
                    const float azimuthDegrees,
                    const float elevationDegrees,
                    const float altitudeFeet) noexcept
{
    hud::TargetInputSample& target = sample.target;
    target.valid = true;
    target.rangeMeters = rangeNm * kNauticalMileToMeters;
    target.closingSpeedMps = closureKts * kKnotsToMetersPerSecond;
    target.aspectRad = aspectDegrees * kDegreesToRadians;
    target.azimuthRad = azimuthDegrees * kDegreesToRadians;
    target.elevationRad = elevationDegrees * kDegreesToRadians;
    target.altitudeMeters = altitudeFeet * kFeetToMeters;
}

void ApplyArmedMode(hud::HudInputSample& sample,
                    const hud::HudMasterMode masterMode,
                    const hud::HudWeaponMode weaponMode,
                    const hud::HudGunMode gunMode) noexcept
{
    sample.weapon.masterMode = masterMode;
    sample.weapon.weaponMode = weaponMode;
    sample.weapon.gunMode = gunMode;
    sample.weapon.masterArm = true;
}

/** Fills the launch zone and derives its state flags from the current target range. */
void ApplyLaunchZone(hud::HudInputSample& sample,
                     const float rmax1Nm,
                     const float rmax2Nm,
                     const float rmin2Nm,
                     const float rmin1Nm) noexcept
{
    const float rangeNm = sample.target.rangeMeters / kNauticalMileToMeters;
    hud::LaunchZone& zone = sample.weapon.launchZone;
    zone.rmax1Nm = rmax1Nm;
    zone.rmax2Nm = rmax2Nm;
    zone.rmin2Nm = rmin2Nm;
    zone.rmin1Nm = rmin1Nm;
    zone.inNoEscapeZone = rangeNm >= rmin2Nm && rangeNm <= rmax2Nm;
    zone.tooClose = rangeNm < rmin1Nm;
}

/** Launch state of one flight condition at a given NED position. */
GunLaunchState LaunchStateOf(const FlightCondition& condition, const Vec3d& positionNedMeters) noexcept
{
    return GunLaunchState {
        positionNedMeters,
        VelocityNedMps(condition),
        condition.headingDegrees * kDegreesToRadians,
        condition.pitchDegrees * kDegreesToRadians,
        condition.rollDegrees * kDegreesToRadians};
}

/** Flight condition one simulation tick earlier in a steady pull at the scene load factor. */
FlightCondition PreviousFlightCondition(const FlightCondition& condition) noexcept
{
    const float pitch = condition.pitchDegrees * kDegreesToRadians;
    const float roll = condition.rollDegrees * kDegreesToRadians;
    const float speedMps = condition.trueAirspeedKts * kKnotsToMetersPerSecond;
    const float pitchRateRadPerSecond =
        (condition.loadFactor - std::cos(pitch) * std::cos(roll)) * kGravityMps2 / speedMps;
    const float stepDegrees =
        pitchRateRadPerSecond * static_cast<float>(kHudSimulationStepSeconds) / kDegreesToRadians;

    // 3-2-1 Euler rates of a rotation about the body lateral axis alone.
    FlightCondition previous = condition;
    const float headingStepDegrees = stepDegrees * std::sin(roll) / std::cos(pitch);
    previous.headingDegrees -= headingStepDegrees;
    previous.pitchDegrees -= stepDegrees * std::cos(roll);
    previous.rollDegrees -= headingStepDegrees * std::sin(pitch);
    return previous;
}

/**
 * Replays the turn that leads to the scene, because the EEGS funnel shows where
 * the rounds fired during that turn are now: a straight history would collapse
 * the funnel onto the gun cross whatever the load factor.
 */
void ApplyGunTrajectory(hud::HudInputSample& sample, const FlightCondition& condition)
{
    const Vec3d position {0.0, 0.0, -static_cast<double>(sample.aircraft.altitudeMeters)};
    std::array<GunLaunchState, kGunTurnHistoryTicks> latestFirst {};
    FlightCondition pastCondition = condition;
    Vec3d pastPosition = position;
    for (GunLaunchState& launchState : latestFirst)
    {
        launchState = LaunchStateOf(pastCondition, pastPosition);
        pastPosition.x -= launchState.groundVelocityNedMps.x * kHudSimulationStepSeconds;
        pastPosition.y -= launchState.groundVelocityNedMps.y * kHudSimulationStepSeconds;
        pastPosition.z -= launchState.groundVelocityNedMps.z * kHudSimulationStepSeconds;
        pastCondition = PreviousFlightCondition(pastCondition);
    }

    const EnvironmentControls environment {};
    GunProjectileSimulation projectiles;
    projectiles.Reset(LaunchStateOf(pastCondition, pastPosition), environment);
    for (auto launchState = latestFirst.rbegin(); launchState != latestFirst.rend(); ++launchState)
    {
        projectiles.Step(*launchState, environment);
    }
    sample.gunTrajectory = projectiles.BuildSnapshot(position);
}

hud::HudInputSample BuildNavigationScene(const float elapsedSeconds) noexcept
{
    const float wave = LoopWave(elapsedSeconds);
    const float approach = LoopApproach(elapsedSeconds);
    hud::HudInputSample sample;
    ApplyFlightCondition(
        sample,
        FlightCondition {
            47.0f + 6.0f * wave, 5.5f + 1.5f * wave, 12.0f + 14.0f * wave, 3.2f, 452.0f + 8.0f * wave,
            362.0f + 9.0f * wave, 15280.0f + 260.0f * wave, 14150.0f + 260.0f * wave, 1.2f, 4.6f});
    ApplySteerpoint(
        sample, SteerpointCondition {4, 21.0f - 1.5f * approach, 6.0f - 6.0f * wave, 167.0f - 12.0f * approach});
    return sample;
}

hud::HudInputSample BuildRadarMissileScene(const float elapsedSeconds)
{
    const float wave = LoopWave(elapsedSeconds);
    const float approach = LoopApproach(elapsedSeconds);
    hud::HudInputSample sample;
    ApplyFlightCondition(
        sample,
        FlightCondition {
            312.0f, 4.0f + 0.6f * wave, -8.0f + 8.0f * wave, 2.8f, 548.0f, 412.0f, 24360.0f, 22900.0f, 1.4f, 5.1f});
    ApplyArmedMode(
        sample, hud::HudMasterMode::AirToAir, hud::HudWeaponMode::AirToAirMissile, hud::HudGunMode::None);
    ApplyAirTarget(sample, 14.6f - 6.0f * approach, 870.0f, 165.0f, 3.4f - 1.0f * wave, -2.6f + 0.3f * wave, 21300.0f);
    ApplyLaunchZone(sample, 21.0f, 12.5f, 3.2f, 1.4f);
    sample.weapon.selectedWeaponLabel = "AIM-120C";
    sample.weapon.selectedWeaponMnemonic = "MRM";
    sample.weapon.selectedWeaponQuantity = 4;
    sample.weapon.selectedMissileTimeOfFlightSeconds = 31.0f - 12.0f * approach;
    sample.weapon.radarGuidedMissile = true;
    sample.weapon.missileReticleRadiusMils =
        ComputeMissileReticleRadiusMils(sample.weapon.launchZone, sample.target, MissileType::Aim120C);
    return sample;
}

hud::HudInputSample BuildInfraredMissileScene(const float elapsedSeconds)
{
    const float wave = LoopWave(elapsedSeconds);
    const float approach = LoopApproach(elapsedSeconds);
    hud::HudInputSample sample;
    ApplyFlightCondition(
        sample,
        FlightCondition {
            128.0f + 4.0f * wave, 6.0f, 24.0f + 10.0f * wave, 5.6f, 463.0f, 388.0f, 13240.0f, 12100.0f, 3.4f, 6.2f});
    ApplyArmedMode(
        sample, hud::HudMasterMode::AirToAir, hud::HudWeaponMode::AirToAirMissile, hud::HudGunMode::None);
    ApplyAirTarget(sample, 1.7f - 0.6f * approach, 145.0f, 40.0f, -1.3f + 1.6f * wave, -2.4f, 13600.0f);
    ApplyLaunchZone(sample, 4.6f, 2.4f, 0.7f, 0.4f);
    sample.weapon.selectedWeaponLabel = "AIM-9M";
    sample.weapon.selectedWeaponMnemonic = "SRM";
    sample.weapon.selectedWeaponQuantity = 2;
    sample.weapon.selectedMissileTimeOfFlightSeconds = 6.0f;
    sample.weapon.missileReticleRadiusMils = 32.5f;
    return sample;
}

hud::HudInputSample BuildGunScene(const float elapsedSeconds, const bool locked)
{
    const float wave = LoopWave(elapsedSeconds);
    const float approach = LoopApproach(elapsedSeconds);
    hud::HudInputSample sample;
    const FlightCondition condition {
        265.0f, 7.0f + wave, -32.0f + 12.0f * wave, 7.2f, 418.0f, 352.0f, 12420.0f, 11300.0f, 4.2f, 6.8f};
    ApplyFlightCondition(sample, condition);
    ApplyArmedMode(
        sample, hud::HudMasterMode::AirToAir, hud::HudWeaponMode::AirToAirGun, hud::HudGunMode::Eegs);
    ApplyAirTarget(sample, 0.42f - 0.10f * approach, 65.0f, 30.0f, -0.9f + 0.5f * wave, -3.6f, 12600.0f);
    sample.weapon.gunRoundsRemaining = 510;
    sample.weapon.targetWingspanMeters = kFighterWingspanMeters;
    sample.weapon.targetLocked = locked;
    sample.weapon.triggerHeld = true;
    ApplyGunTrajectory(sample, condition);
    return sample;
}

hud::HudInputSample BuildCcipScene(const float elapsedSeconds) noexcept
{
    const float wave = LoopWave(elapsedSeconds);
    const float approach = LoopApproach(elapsedSeconds);
    hud::HudInputSample sample;
    ApplyFlightCondition(
        sample,
        FlightCondition {
            23.0f, -13.0f + 0.5f * wave, 4.0f * wave, 1.6f, 498.0f, 438.0f, 7460.0f - 1900.0f * approach,
            5980.0f - 1900.0f * approach, 1.0f, 5.4f});
    ApplyArmedMode(
        sample, hud::HudMasterMode::AirToGround, hud::HudWeaponMode::AirToGroundCcip, hud::HudGunMode::None);
    ApplySteerpoint(sample, SteerpointCondition {7, 2.4f - 0.9f * approach, -4.0f, 17.3f - 6.5f * approach});
    sample.airGround.valid = true;
    sample.airGround.slantRangeMeters = (2.6f - 0.9f * approach) * kNauticalMileToMeters;
    sample.airGround.pipperAzimuthRad = (0.5f + 0.8f * wave) * kDegreesToRadians;
    sample.airGround.pipperDepressionRad = (10.4f - 1.4f * approach) * kDegreesToRadians;
    sample.airGround.fallLineAzimuthRad = sample.airGround.pipperAzimuthRad;
    sample.airGround.solutionCueValid = false;
    sample.airGround.pullupAnticipationCueValid = true;
    sample.airGround.pullupAnticipationCueDepressionRad = (4.6f - 1.4f * approach) * kDegreesToRadians;
    return sample;
}

hud::HudInputSample BuildCcrpScene(const float elapsedSeconds) noexcept
{
    const float wave = LoopWave(elapsedSeconds);
    const float approach = LoopApproach(elapsedSeconds);
    hud::HudInputSample sample;
    ApplyFlightCondition(
        sample,
        FlightCondition {
            94.0f, 2.2f, 6.0f - 4.0f * wave, kCcrpAngleOfAttackDegrees, 512.0f, 470.0f, 6220.0f, 5000.0f, 1.1f, 4.9f});
    ApplyArmedMode(
        sample, hud::HudMasterMode::AirToGround, hud::HudWeaponMode::AirToGroundCcrp, hud::HudGunMode::None);
    ApplySteerpoint(
        sample, SteerpointCondition {8, 3.5f - 0.95f * approach, 1.6f - 1.0f * approach, 24.6f - 6.7f * approach});
    // The target is the steerpoint. The steering error is its lateral offset from
    // the flight path, measured along the horizon.
    const float azimuthRad = sample.navigation.azimuthRad;
    const float depressionRad = -sample.navigation.elevationRad;
    const float rollRad = sample.aircraft.rollRad;
    sample.airGround.valid = true;
    sample.airGround.slantRangeMeters = sample.navigation.slantRangeMeters;
    sample.airGround.targetCueVisible = true;
    sample.airGround.targetAzimuthRad = azimuthRad;
    sample.airGround.targetDepressionRad = depressionRad;
    sample.airGround.steeringErrorRad = std::cos(rollRad) * azimuthRad +
        std::sin(rollRad) * (kCcrpAngleOfAttackDegrees * kDegreesToRadians - depressionRad);
    sample.airGround.timeToReleaseSeconds = 7.0f - 6.5f * approach;
    return sample;
}

hud::HudInputSample BuildStrafeScene(const float elapsedSeconds) noexcept
{
    const float wave = LoopWave(elapsedSeconds);
    const float approach = LoopApproach(elapsedSeconds);
    hud::HudInputSample sample;
    ApplyFlightCondition(
        sample,
        FlightCondition {
            208.0f, -11.0f + 0.4f * wave, 5.0f * wave, 1.6f, 446.0f, 418.0f, 3240.0f - 900.0f * approach,
            1980.0f - 900.0f * approach, 1.0f, 4.3f});
    ApplyArmedMode(
        sample, hud::HudMasterMode::AirToGround, hud::HudWeaponMode::AirToGroundStrafe, hud::HudGunMode::Strafe);
    ApplySteerpoint(sample, SteerpointCondition {7, 1.6f - 0.6f * approach, -4.0f, 12.9f - 4.8f * approach});
    sample.weapon.gunRoundsRemaining = 510;
    sample.weapon.strafeInRangeFeet = 12000.0f;
    sample.airGround.valid = true;
    sample.airGround.slantRangeMeters = (9800.0f - 4000.0f * approach) * kFeetToMeters;
    sample.airGround.pipperAzimuthRad = 0.5f * wave * kDegreesToRadians;
    sample.airGround.pipperDepressionRad = (5.2f - 0.6f * approach) * kDegreesToRadians;
    return sample;
}

hud::HudInputSample BuildIlsScene(const float elapsedSeconds) noexcept
{
    const float wave = LoopWave(elapsedSeconds);
    const float approach = LoopApproach(elapsedSeconds);
    hud::HudInputSample sample;
    ApplyFlightCondition(
        sample,
        FlightCondition {
            271.0f + 1.5f * wave, 8.6f + 0.6f * wave, 3.0f * wave, 11.6f, 152.0f, 146.0f,
            1480.0f - 420.0f * approach, 1240.0f - 420.0f * approach, 1.0f, 3.8f});
    sample.weapon.masterMode = hud::HudMasterMode::Landing;
    sample.approach.landingGearDown = true;
    sample.approach.landingModeActive = true;
    sample.approach.runwayReferenceValid = true;
    sample.approach.runwayHeadingRad = 272.0f * kDegreesToRadians;
    sample.approach.runwayDistanceMeters = (3.9f - approach) * kNauticalMileToMeters;
    ApplySteerpoint(sample, SteerpointCondition {1, 3.9f - approach, 4.0f, 92.0f - 24.0f * approach});
    sample.ils.powered = true;
    sample.ils.selected = true;
    sample.ils.signalValid = true;
    sample.ils.localizerDeviationDots = 0.9f - 0.7f * approach;
    sample.ils.glideslopeDeviationDots = -0.6f + 0.5f * approach;
    sample.ils.courseRad = sample.approach.runwayHeadingRad;
    sample.ils.commandSteeringActive = true;
    return sample;
}
} // namespace

const char* ShowcaseSceneLabel(const ShowcaseScene scene) noexcept
{
    switch (scene)
    {
    case ShowcaseScene::Navigation:
        return "NAV";
    case ShowcaseScene::RadarMissile:
        return "A-A AIM-120";
    case ShowcaseScene::InfraredMissile:
        return "A-A AIM-9";
    case ShowcaseScene::GunUnlocked:
        return "EEGS FUNNEL";
    case ShowcaseScene::GunLocked:
        return "EEGS LOCK";
    case ShowcaseScene::Ccip:
        return "CCIP";
    case ShowcaseScene::Ccrp:
        return "CCRP";
    case ShowcaseScene::Strafe:
        return "STRAFE";
    case ShowcaseScene::IlsApproach:
        return "ILS";
    }

    return "NAV";
}

hud::HudInputSample BuildShowcaseSample(const ShowcaseScene scene, const float elapsedSeconds)
{
    const float time = std::isfinite(elapsedSeconds)
        ? std::fmod(std::max(elapsedSeconds, 0.0f), kShowcaseLoopSeconds)
        : 0.0f;
    hud::HudInputSample sample;
    switch (scene)
    {
    case ShowcaseScene::Navigation:
        sample = BuildNavigationScene(time);
        break;
    case ShowcaseScene::RadarMissile:
        sample = BuildRadarMissileScene(time);
        break;
    case ShowcaseScene::InfraredMissile:
        sample = BuildInfraredMissileScene(time);
        break;
    case ShowcaseScene::GunUnlocked:
        sample = BuildGunScene(time, false);
        break;
    case ShowcaseScene::GunLocked:
        sample = BuildGunScene(time, true);
        break;
    case ShowcaseScene::Ccip:
        sample = BuildCcipScene(time);
        break;
    case ShowcaseScene::Ccrp:
        sample = BuildCcrpScene(time);
        break;
    case ShowcaseScene::Strafe:
        sample = BuildStrafeScene(time);
        break;
    case ShowcaseScene::IlsApproach:
        sample = BuildIlsScene(time);
        break;
    }
    sample.aircraft.elapsedSeconds = time;
    sample.aircraft.altitudeLowSettingMeters = 500.0f * kFeetToMeters;
    return sample;
}
} // namespace hud_main
