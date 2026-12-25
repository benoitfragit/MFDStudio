/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief Tests of the showcase scenes, of the freeze/resume state and of the aspect term of the launch zone.
 *
 * Expected values are computed by hand from the documented scene conditions
 * (ISA atmosphere, 30 degree field of view, one page unit per 15 degrees).
 */

#include "hud/HudProjection.h"
#include "hud_main/HudDemoScenes.h"
#include "hud_main/HudShowcaseState.h"
#include "hud_main/HudSimulation.h"

#include <cmath>
#include <set>
#include <string>

#include <gtest/gtest.h>

namespace
{
using hud::HudFrame;
using hud::HudInputSample;
using hud::HudMasterMode;
using hud::HudWeaponMode;
using hud_main::BuildHudDemoScene;
using hud_main::HudDemoScene;
using hud_main::HudShowcaseState;
using hud_main::kHudDemoScenes;

constexpr float kDegreesToRadians = 0.017453292519943295f;
constexpr float kRadiansToDegrees = 57.29577951308232f;

HudFrame FrameOf(const HudDemoScene scene)
{
    return hud::BuildHudFrame(BuildHudDemoScene(scene));
}

// Maximum range of the sample AIM-120C against the scene target seen at another aspect.
float Rmax1At(const HudInputSample& scene, const float aspectDegrees)
{
    hud::TargetInputSample target = scene.target;
    target.aspectRad = aspectDegrees * kDegreesToRadians;
    return hud_main::ComputeLaunchZone(scene.aircraft, target, hud_main::MissileType::Aim120C).rmax1Nm;
}

// Which weapon and landing symbology a scene must put on the HUD.
struct ExpectedSymbology
{
    HudDemoScene scene;
    HudMasterMode master;
    HudWeaponMode weapon;
    bool missile;
    bool targetLimited;
    bool funnel;
    bool tdCircle;
    bool ccip;
    bool strafe;
    bool landing;
    bool ilsBars;
    float fpmY;
    float rollDegrees;
};

struct ExpectedFlightCondition
{
    HudDemoScene scene;
    float headingDegrees;
    float mach;
    float loadFactor;
};

constexpr HudMasterMode kNav = HudMasterMode::Nav;
constexpr HudMasterMode kAa = HudMasterMode::AirToAir;
constexpr HudMasterMode kAg = HudMasterMode::AirToGround;
constexpr HudMasterMode kLdg = HudMasterMode::Landing;
constexpr HudWeaponMode kNone = HudWeaponMode::None;
constexpr HudWeaponMode kMsl = HudWeaponMode::AirToAirMissile;
constexpr HudWeaponMode kGun = HudWeaponMode::AirToAirGun;

// fpmY = -angleOfAttack / 15 with angleOfAttack = 3 deg * n * (p M^2 reference) / (p M^2).
constexpr ExpectedSymbology kExpected[] {
    {HudDemoScene::Navigation, kNav, kNone, false, false, false, false, false, false, false, false, -0.2000f, 0.0f},
    {HudDemoScene::BankedTurn, kNav, kNone, false, false, false, false, false, false, false, false, -0.2309f, 30.0f},
    {HudDemoScene::MissileAttack, kAa, kMsl, true, false, false, false, false, false, false, false, -0.1723f, -15.0f},
    {HudDemoScene::TargetOutsideFov, kAa, kMsl, true, true, false, false, false, false, false, false, -0.1723f, -15.0f},
    {HudDemoScene::GunFunnel, kAa, kGun, false, false, true, false, false, false, false, false, -0.4069f, 40.0f},
    {HudDemoScene::GunLocked, kAa, kGun, false, false, false, true, false, false, false, false, -0.4069f, 40.0f},
    {HudDemoScene::Ccip, kAg, HudWeaponMode::AirToGroundCcip,
     false, false, false, false, true, false, false, false, -0.1237f, 0.0f},
    {HudDemoScene::Strafe, kAg, HudWeaponMode::AirToGroundStrafe,
     false, false, false, false, false, true, false, false, -0.1436f, 0.0f},
    {HudDemoScene::IlsApproach, kLdg, kNone, false, false, false, false, false, false, true, true, -0.4000f, 0.0f},
    {HudDemoScene::IlsNoSignal, kLdg, kNone, false, false, false, false, false, false, true, false, -0.4000f, 0.0f}};

TEST(HudDemoScenes, LabelsAreUnique)
{
    std::set<std::string> labels;
    for (const HudDemoScene scene : kHudDemoScenes)
    {
        labels.insert(hud_main::HudDemoSceneLabel(scene));
    }
    EXPECT_EQ(labels.size(), kHudDemoScenes.size());
}

TEST(HudDemoScenes, EverySceneShowsItsSymbology)
{
    ASSERT_EQ(std::size(kExpected), kHudDemoScenes.size());
    for (const ExpectedSymbology& expected : kExpected)
    {
        SCOPED_TRACE(hud_main::HudDemoSceneLabel(expected.scene));
        const HudInputSample sample = BuildHudDemoScene(expected.scene);
        const HudFrame frame = hud::BuildHudFrame(sample);
        EXPECT_EQ(sample.weapon.masterMode, expected.master);
        EXPECT_EQ(sample.weapon.weaponMode, expected.weapon);
        EXPECT_EQ(frame.weapon.targetVisible, expected.missile);
        EXPECT_EQ(frame.weapon.targetLimited, expected.targetLimited);
        EXPECT_EQ(frame.weapon.missileLimitXVisible, expected.targetLimited);
        EXPECT_EQ(frame.gun.eegsFunnelVisible, expected.funnel);
        EXPECT_EQ(frame.gun.tdCircleVisible, expected.tdCircle);
        EXPECT_FALSE(frame.gun.tdCircleLimited);
        EXPECT_EQ(frame.airGround.ccipVisible, expected.ccip);
        EXPECT_FALSE(frame.airGround.ccipPipperLimited);
        EXPECT_EQ(frame.gun.strafeVisible, expected.strafe);
        EXPECT_FALSE(frame.gun.strafePipperLimited);
        EXPECT_EQ(frame.approach.landingVisible, expected.landing);
        EXPECT_EQ(frame.ils.barsVisible, expected.ilsBars);
        EXPECT_FALSE(frame.attitude.fpmLimited);
        EXPECT_NEAR(frame.attitude.fpmPosition.x, 0.0f, 1.0e-3f);
        EXPECT_NEAR(frame.attitude.fpmPosition.y, expected.fpmY, 2.0e-3f);
        EXPECT_NEAR(frame.attitude.displayRollDegrees, expected.rollDegrees, 1.0e-3f);
    }
}

TEST(HudDemoScenes, EverySceneShowsItsFlightCondition)
{
    // Load factor of a steady path: cos(flight path) / cos(bank), computed by hand.
    constexpr ExpectedFlightCondition kConditions[] {
        {HudDemoScene::Navigation, 47.0f, 0.70f, 1.0000f},
        {HudDemoScene::BankedTurn, 47.0f, 0.70f, 1.1547f},
        {HudDemoScene::MissileAttack, 147.0f, 0.85f, 1.0346f},
        {HudDemoScene::TargetOutsideFov, 147.0f, 0.85f, 1.0346f},
        {HudDemoScene::GunFunnel, 147.0f, 0.85f, 3.0000f},
        {HudDemoScene::GunLocked, 147.0f, 0.85f, 3.0000f},
        {HudDemoScene::Ccip, 23.0f, 0.70f, 0.9511f},
        {HudDemoScene::Strafe, 23.0f, 0.65f, 0.9848f},
        {HudDemoScene::IlsApproach, 92.0f, 0.23f, 0.9990f},
        {HudDemoScene::IlsNoSignal, 92.0f, 0.23f, 0.9990f}};
    ASSERT_EQ(std::size(kConditions), kHudDemoScenes.size());
    for (const ExpectedFlightCondition& expected : kConditions)
    {
        SCOPED_TRACE(hud_main::HudDemoSceneLabel(expected.scene));
        const hud::AircraftState aircraft = hud::BuildAircraftStateForHud(BuildHudDemoScene(expected.scene).aircraft);
        EXPECT_NEAR(aircraft.headingDegrees, expected.headingDegrees, 1.0e-3f);
        EXPECT_NEAR(aircraft.mach, expected.mach, 1.0e-4f);
        EXPECT_NEAR(aircraft.normalLoadG, expected.loadFactor, 5.0e-4f);
    }
}

TEST(HudDemoScenes, ScenesAreDeterministic)
{
    for (const HudDemoScene scene : kHudDemoScenes)
    {
        SCOPED_TRACE(hud_main::HudDemoSceneLabel(scene));
        const HudInputSample first = BuildHudDemoScene(scene);
        const HudInputSample second = BuildHudDemoScene(scene);
        EXPECT_EQ(first.aircraft.pitchRad, second.aircraft.pitchRad);
        EXPECT_EQ(first.target.closingSpeedMps, second.target.closingSpeedMps);
        EXPECT_EQ(first.airGround.pipperDepressionRad, second.airGround.pipperDepressionRad);
        EXPECT_EQ(first.gunTrajectory.points[0].downMeters, second.gunTrajectory.points[0].downMeters);
    }
}

TEST(HudDemoScenes, SteadyScenesKeepTheirFlightPathAndLoadFactor)
{
    const HudInputSample turn = BuildHudDemoScene(HudDemoScene::BankedTurn);
    EXPECT_NEAR(turn.aircraft.downSpeedMps, 0.0f, 1.0e-3f);
    EXPECT_NEAR(turn.aircraft.normalLoadFactor, 1.1547f, 1.0e-3f);

    // cos(2 deg) / cos(15 deg) and a 2 degree climb at Mach 0.85, 20000 ft (268.6 m/s).
    const HudInputSample missile = BuildHudDemoScene(HudDemoScene::MissileAttack);
    EXPECT_NEAR(missile.aircraft.normalLoadFactor, 1.0347f, 1.0e-3f);
    EXPECT_NEAR(missile.aircraft.downSpeedMps, -9.37f, 0.05f);

    EXPECT_NEAR(BuildHudDemoScene(HudDemoScene::GunFunnel).aircraft.normalLoadFactor, 3.0f, 1.0e-5f);
}

TEST(HudDemoScenes, MissileScenesAreOutsideTheNoEscapeZone)
{
    for (const HudDemoScene scene : {HudDemoScene::MissileAttack, HudDemoScene::TargetOutsideFov})
    {
        const HudFrame frame = FrameOf(scene);
        EXPECT_FALSE(frame.weapon.launchZone.inNoEscapeZone);
        EXPECT_FALSE(frame.weapon.launchZone.tooClose);
        EXPECT_TRUE(frame.weapon.rangeCueVisible);
    }
}

TEST(HudDemoScenes, TargetGeometryMatchesTheHandComputedReference)
{
    const HudInputSample sample = BuildHudDemoScene(HudDemoScene::MissileAttack);
    const HudFrame frame = hud::BuildHudFrame(sample);
    // Azimuth +4 and elevation -3 degrees.
    EXPECT_NEAR(frame.weapon.targetPosition.x, 4.0f / 15.0f, 1.0e-4f);
    EXPECT_NEAR(frame.weapon.targetPosition.y, -0.2f, 1.0e-4f);
    // 267.95 m/s of own speed on the sight line plus 230 * cos(60 deg) from the target.
    EXPECT_NEAR(sample.target.closingSpeedMps, 382.95f, 0.5f);
    // The NED down component of the sight line is -0.0457: the target is above.
    EXPECT_NEAR(sample.target.altitudeMeters, 6096.0f + 0.0457f * sample.target.rangeMeters, 25.0f);

    const HudInputSample offHud = BuildHudDemoScene(HudDemoScene::TargetOutsideFov);
    EXPECT_NEAR(hud::BuildHudFrame(offHud).weapon.targetPosition.x, -1.0f, 1.0e-4f);
    EXPECT_GT(offHud.target.altitudeMeters, 0.0f);

    const HudFrame locked = FrameOf(HudDemoScene::GunLocked);
    EXPECT_NEAR(locked.gun.tdCirclePosition.x, 2.0f / 15.0f, 1.0e-4f);
    EXPECT_NEAR(locked.gun.tdCirclePosition.y, -5.0f / 15.0f, 1.0e-4f);
}

TEST(HudDemoScenes, CcipPipperIsTheImpactPoint)
{
    const HudInputSample sample = BuildHudDemoScene(HudDemoScene::Ccip);
    const HudFrame frame = hud::BuildHudFrame(sample);
    // 879.6 m above ground, 18 degree dive, 235.0 m/s: fall 7.90 s, throw 1766 m,
    // impact 26.5 degrees below the horizon and 10.3 degrees below the nose.
    EXPECT_NEAR(sample.airGround.pipperDepressionRad * kRadiansToDegrees, 10.33f, 0.05f);
    EXPECT_NEAR(frame.airGround.ccipPipperPosition.y, -0.689f, 4.0e-3f);
    EXPECT_NEAR(sample.airGround.slantRangeMeters, 1973.0f, 5.0f);
    EXPECT_TRUE(frame.airGround.solutionCueVisible);
    EXPECT_TRUE(frame.airGround.pullupAnticipationCueVisible);
    EXPECT_LT(sample.aircraft.radioAltitudeMeters, 900.0f);
}

TEST(HudDemoScenes, StrafePipperRayMeetsTheGround)
{
    const HudInputSample sample = BuildHudDemoScene(HudDemoScene::Strafe);
    const HudFrame frame = hud::BuildHudFrame(sample);
    EXPECT_NEAR(frame.gun.strafePipperPosition.y, -4.0f / 15.0f, 1.0e-4f);
    // Pitch -10 + 2.154 = -7.846 degrees: 599.2 m / sin(11.846 degrees).
    EXPECT_NEAR(sample.airGround.slantRangeMeters, 2919.0f, 5.0f);
    EXPECT_TRUE(frame.gun.strafeInRangeCueVisible);
}

TEST(HudDemoScenes, IlsDeviationsFollowTheRunwayGeometry)
{
    // Threshold 4300 m ahead and 150 m right, 340.1 m below: 1.998 degrees right of
    // the course and 4.522 degrees down against the 3 degree beam, 2.5 degrees per dot.
    const HudInputSample sample = BuildHudDemoScene(HudDemoScene::IlsApproach);
    EXPECT_NEAR(sample.ils.localizerDeviationDots, 0.799f, 2.0e-3f);
    EXPECT_NEAR(sample.ils.glideslopeDeviationDots, -0.609f, 2.0e-3f);
    EXPECT_TRUE(hud::BuildHudFrame(sample).ils.commandSteeringVisible);
    EXPECT_FALSE(BuildHudDemoScene(HudDemoScene::IlsNoSignal).ils.signalValid);
    EXPECT_FALSE(FrameOf(HudDemoScene::IlsNoSignal).ils.commandSteeringVisible);
}

TEST(HudShowcaseState, FreezesAndResumes)
{
    HudShowcaseState state;
    EXPECT_FALSE(state.IsFrozen());
    EXPECT_TRUE(state.CanFire());
    EXPECT_TRUE(state.SimulationAdvances(true));
    EXPECT_FALSE(state.SimulationAdvances(false));
    EXPECT_FALSE(state.Leave());

    state.Select(HudDemoScene::Strafe);
    EXPECT_TRUE(state.IsFrozen());
    EXPECT_EQ(state.Scene(), HudDemoScene::Strafe);
    EXPECT_EQ(state.Inputs().weapon.weaponMode, HudWeaponMode::AirToGroundStrafe);
    EXPECT_FALSE(state.CanFire());
    EXPECT_FALSE(state.SimulationAdvances(true));

    // Selecting another scene without leaving replaces both the scene and its sample.
    state.Select(HudDemoScene::Ccip);
    EXPECT_EQ(state.Scene(), HudDemoScene::Ccip);
    EXPECT_EQ(state.Inputs().weapon.weaponMode, HudWeaponMode::AirToGroundCcip);
    EXPECT_TRUE(state.Leave());
    EXPECT_FALSE(state.IsFrozen());
    EXPECT_TRUE(state.CanFire());
}

TEST(HudShowcaseState, RunButtonLeavesAFrozenSceneRunning)
{
    HudShowcaseState state;
    bool running = true;
    state.ToggleRun(running);
    EXPECT_FALSE(running);
    state.ToggleRun(running);
    EXPECT_TRUE(running);

    for (const bool before : {true, false})
    {
        running = before;
        state.Select(HudDemoScene::Navigation);
        state.ToggleRun(running);
        EXPECT_TRUE(running);
        EXPECT_FALSE(state.IsFrozen());
    }
}

TEST(HudLaunchZoneAspect, LeftAndRightWeighTheSameAndNoseOnIsLongest)
{
    const HudInputSample scene = BuildHudDemoScene(HudDemoScene::MissileAttack);
    EXPECT_NEAR(Rmax1At(scene, 120.0f), Rmax1At(scene, -120.0f), 1.0e-3f);
    EXPECT_NEAR(Rmax1At(scene, -120.0f), Rmax1At(scene, 240.0f), 1.0e-3f);
    for (const float aspect : {0.0f, 60.0f, 120.0f, -120.0f, 170.0f, -170.0f})
    {
        EXPECT_GT(Rmax1At(scene, 180.0f), Rmax1At(scene, aspect)) << aspect;
    }
}
} // namespace
