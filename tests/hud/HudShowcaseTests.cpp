/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief Tests of the scripted demonstration scenes of the HUD client.
 */

#include "hud/HudProjection.h"
#include "hud_main/HudAircraftDynamics.h"
#include "hud_main/HudShowcase.h"

#include <cmath>
#include <cstddef>
#include <limits>
#include <set>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace
{
using hud_main::BuildShowcaseSample;
using hud_main::kShowcaseLoopSeconds;
using hud_main::kShowcaseScenes;
using hud_main::ShowcaseScene;
using hud_main::ShowcaseSceneLabel;

constexpr int kLoopSampleCount = 48;

float LoopSampleTime(const int index)
{
    return kShowcaseLoopSeconds * static_cast<float>(index) / static_cast<float>(kLoopSampleCount);
}

float FlagValue(const bool flag)
{
    return flag ? 1.0f : 0.0f;
}

/** Flattens the motion-related facts of a sample; the scene clock itself is left out. */
std::vector<float> CollectFacts(const hud::HudInputSample& sample)
{
    const hud::AircraftInputSample& aircraft = sample.aircraft;
    const hud::TargetInputSample& target = sample.target;
    const hud::WeaponInputSample& weapon = sample.weapon;
    const hud::AirGroundInputSample& airGround = sample.airGround;
    const hud::NavigationInputSample& navigation = sample.navigation;
    std::vector<float> facts {
        aircraft.yawRad, aircraft.pitchRad, aircraft.rollRad, aircraft.headingRad,
        aircraft.altitudeMeters, aircraft.radioAltitudeMeters,
        aircraft.northSpeedMps, aircraft.eastSpeedMps, aircraft.downSpeedMps,
        aircraft.mach, aircraft.normalLoadFactor, aircraft.throttleRatio,
        aircraft.specificEnergyRateMps, aircraft.calibratedAirspeedMps,
        aircraft.maximumNormalLoadFactor, aircraft.altitudeLowSettingMeters,
        FlagValue(target.valid), target.rangeMeters, target.closingSpeedMps, target.aspectRad,
        target.azimuthRad, target.elevationRad, target.altitudeMeters,
        FlagValue(weapon.masterArm), FlagValue(weapon.targetLocked), FlagValue(weapon.triggerHeld),
        weapon.launchZone.rmax1Nm, weapon.launchZone.rmax2Nm,
        weapon.launchZone.rmin2Nm, weapon.launchZone.rmin1Nm,
        weapon.selectedMissileTimeOfFlightSeconds, weapon.targetWingspanMeters,
        weapon.strafeInRangeFeet, weapon.missileReticleRadiusMils,
        FlagValue(airGround.valid), airGround.slantRangeMeters,
        airGround.pipperAzimuthRad, airGround.pipperDepressionRad, airGround.fallLineAzimuthRad,
        airGround.pullupAnticipationCueDepressionRad, airGround.timeToReleaseSeconds,
        FlagValue(airGround.targetCueVisible), airGround.targetAzimuthRad,
        airGround.targetDepressionRad, airGround.steeringErrorRad,
        FlagValue(navigation.steerpointValid), static_cast<float>(navigation.steerpointNumber),
        navigation.distanceMeters, navigation.slantRangeMeters, navigation.relativeBearingRad,
        navigation.azimuthRad, navigation.elevationRad, navigation.timeToGoSeconds,
        sample.approach.runwayHeadingRad, sample.approach.runwayDistanceMeters,
        sample.ils.localizerDeviationDots, sample.ils.glideslopeDeviationDots, sample.ils.courseRad};
    for (const hud::GunTrajectoryPointNed& point : sample.gunTrajectory.points)
    {
        facts.push_back(FlagValue(point.valid));
        facts.push_back(point.northMeters);
        facts.push_back(point.eastMeters);
        facts.push_back(point.downMeters);
        facts.push_back(point.ageSeconds);
    }
    return facts;
}

/** Symbology families that are mutually exclusive between the scenes. */
struct ExpectedFamilies
{
    bool missile = false;
    bool gunFunnel = false;
    bool gunLocked = false;
    bool ccip = false;
    bool ccrp = false;
    bool strafe = false;
    bool landing = false;
};

ExpectedFamilies FamiliesOf(const ShowcaseScene scene)
{
    ExpectedFamilies expected;
    expected.missile = scene == ShowcaseScene::RadarMissile || scene == ShowcaseScene::InfraredMissile;
    expected.gunFunnel = scene == ShowcaseScene::GunUnlocked;
    expected.gunLocked = scene == ShowcaseScene::GunLocked;
    expected.ccip = scene == ShowcaseScene::Ccip;
    expected.ccrp = scene == ShowcaseScene::Ccrp;
    expected.strafe = scene == ShowcaseScene::Strafe;
    expected.landing = scene == ShowcaseScene::IlsApproach;
    return expected;
}

TEST(HudShowcaseTests, EverySceneIsFiniteAndDeterministicOverTheLoop)
{
    for (const ShowcaseScene scene : kShowcaseScenes)
    {
        SCOPED_TRACE(ShowcaseSceneLabel(scene));
        for (int index = 0; index < kLoopSampleCount; ++index)
        {
            const float time = LoopSampleTime(index);
            SCOPED_TRACE(time);
            const std::vector<float> facts = CollectFacts(BuildShowcaseSample(scene, time));
            for (const float fact : facts)
            {
                EXPECT_TRUE(std::isfinite(fact));
            }
            EXPECT_EQ(facts, CollectFacts(BuildShowcaseSample(scene, time)));
        }
    }
}

TEST(HudShowcaseTests, EverySceneReturnsToItsStartWithoutJump)
{
    constexpr float kFrameSeconds = 0.02f;
    for (const ShowcaseScene scene : kShowcaseScenes)
    {
        SCOPED_TRACE(ShowcaseSceneLabel(scene));
        const std::vector<float> start = CollectFacts(BuildShowcaseSample(scene, 0.0f));
        const std::vector<float> next = CollectFacts(BuildShowcaseSample(scene, kFrameSeconds));
        const std::vector<float> last =
            CollectFacts(BuildShowcaseSample(scene, kShowcaseLoopSeconds - kFrameSeconds));
        EXPECT_EQ(CollectFacts(BuildShowcaseSample(scene, kShowcaseLoopSeconds)), start);

        // A periodic motion moves as much in the frame before the wrap as in the
        // frame after it; anything larger is a visible jump.
        ASSERT_EQ(last.size(), start.size());
        for (std::size_t index = 0U; index < start.size(); ++index)
        {
            SCOPED_TRACE("fact " + std::to_string(index));
            const float regularStep = std::fabs(next[index] - start[index]);
            const float rounding = 1.0e-4f * std::fmax(1.0f, std::fabs(start[index]));
            EXPECT_NEAR(last[index], start[index], 1.5f * regularStep + rounding);
        }
    }
}

TEST(HudShowcaseTests, GunTrajectoryReflectsTheTurnOfTheScene)
{
    for (const ShowcaseScene scene : {ShowcaseScene::GunUnlocked, ShowcaseScene::GunLocked})
    {
        SCOPED_TRACE(ShowcaseSceneLabel(scene));
        const hud::HudInputSample sample = BuildShowcaseSample(scene, 0.0f);
        const hud_main::Quaterniond attitude = hud_main::QuaternionFromEuler321(
            hud_main::EulerAnglesRad {sample.aircraft.yawRad, sample.aircraft.pitchRad, sample.aircraft.rollRad});
        const hud::GunTrajectoryPointNed& farthest = sample.gunTrajectory.points.back();
        ASSERT_TRUE(farthest.valid);
        const hud_main::Vec3d body = hud_main::RotateNedToBody(
            attitude, hud_main::Vec3d {farthest.northMeters, farthest.eastMeters, farthest.downMeters});
        // At 4.2 g and 215 m/s the nose turns at 0.153 rad/s: rounds fired 0.92 s
        // ago left 0.141 rad below the present boresight, plus the aircraft climb
        // of about 0.5 * 33 * 0.92^2 / 903 = 0.015 rad since then.
        EXPECT_NEAR(std::atan2(body.z, body.x), 0.156, 0.01);
        EXPECT_NEAR(std::atan2(body.y, body.x), 0.0, 0.01);
    }
}

TEST(HudShowcaseTests, InvalidTimesGiveTheStillImage)
{
    const float invalidTimes[] {
        -1.0f,
        std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::infinity(),
        -std::numeric_limits<float>::infinity()};
    for (const ShowcaseScene scene : kShowcaseScenes)
    {
        SCOPED_TRACE(ShowcaseSceneLabel(scene));
        const std::vector<float> still = CollectFacts(BuildShowcaseSample(scene, 0.0f));
        for (const float time : invalidTimes)
        {
            const hud::HudInputSample sample = BuildShowcaseSample(scene, time);
            EXPECT_EQ(CollectFacts(sample), still);
            EXPECT_FLOAT_EQ(sample.aircraft.elapsedSeconds, 0.0f);
        }
    }
}

TEST(HudShowcaseTests, EverySceneHasItsOwnLabel)
{
    std::set<std::string> labels;
    for (const ShowcaseScene scene : kShowcaseScenes)
    {
        labels.insert(ShowcaseSceneLabel(scene));
    }
    EXPECT_EQ(labels.size(), kShowcaseScenes.size());
}

TEST(HudShowcaseTests, EverySceneShowsItsSymbologyFamilyAndHidesTheOthers)
{
    for (const ShowcaseScene scene : kShowcaseScenes)
    {
        SCOPED_TRACE(ShowcaseSceneLabel(scene));
        const ExpectedFamilies expected = FamiliesOf(scene);
        for (int index = 0; index < kLoopSampleCount; ++index)
        {
            SCOPED_TRACE(LoopSampleTime(index));
            const hud::HudInputSample sample = BuildShowcaseSample(scene, LoopSampleTime(index));
            const hud::HudFrame frame = hud::BuildHudFrame(sample);
            EXPECT_EQ(frame.weapon.airToAirVisible, expected.missile);
            EXPECT_EQ(frame.weapon.targetVisible, expected.missile);
            EXPECT_EQ(frame.weapon.dynamicLaunchZoneVisible, expected.missile);
            EXPECT_EQ(frame.gun.eegsFunnelVisible, expected.gunFunnel);
            EXPECT_EQ(frame.gun.tdCircleVisible, expected.gunLocked);
            EXPECT_EQ(frame.airGround.ccipVisible, expected.ccip);
            EXPECT_EQ(frame.airGround.ccrpVisible, expected.ccrp);
            EXPECT_EQ(frame.airGround.ccrpTargetVisible, expected.ccrp);
            EXPECT_EQ(frame.gun.strafeVisible, expected.strafe);
            EXPECT_EQ(frame.approach.landingVisible, expected.landing);
            EXPECT_EQ(frame.ils.barsVisible, expected.landing);
            EXPECT_EQ(frame.ils.commandSteeringVisible, expected.landing);
        }
    }
}

TEST(HudShowcaseTests, FlightPathMarkerIsNeverLimited)
{
    for (const ShowcaseScene scene : kShowcaseScenes)
    {
        SCOPED_TRACE(ShowcaseSceneLabel(scene));
        for (int index = 0; index < kLoopSampleCount; ++index)
        {
            SCOPED_TRACE(LoopSampleTime(index));
            const hud::HudFrame frame = hud::BuildHudFrame(BuildShowcaseSample(scene, LoopSampleTime(index)));
            EXPECT_FALSE(frame.attitude.fpmLimited);
        }
    }
}
} // namespace
