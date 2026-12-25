/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief Tests of the air-data, reticle, steerpoint and CCRP facts published by the mini-simulation.
 */

#include "hud_main/HudPhysics.h"
#include "hud_main/HudSimulation.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include <gtest/gtest.h>

namespace
{
using hud_main::ComputeMissileReticleRadiusMils;
using hud_main::HudSimulation;
using hud_main::MissileType;
using hud_main::SimulationControls;

constexpr float kPi = 3.14159265358979323846f;
constexpr float kNauticalMileToMeters = 1852.0f;
constexpr int kTicksPerSecond = 50;

void StepSeconds(HudSimulation& simulation, const int seconds)
{
    for (int tick = 0; tick < seconds * kTicksPerSecond; ++tick)
    {
        simulation.Step();
    }
}

SimulationControls CcrpControls()
{
    SimulationControls controls;
    controls.pilot.masterMode = hud::HudMasterMode::AirToGround;
    controls.pilot.weaponMode = hud::HudWeaponMode::AirToGroundCcrp;
    return controls;
}

float ReticleRadiusAt(const float rangeNm, const MissileType missile)
{
    hud::LaunchZone zone;
    zone.rmax1Nm = 20.0f;
    zone.rmax2Nm = 12.0f;
    zone.rmin2Nm = 4.0f;
    zone.rmin1Nm = 2.0f;
    hud::TargetInputSample target;
    target.valid = true;
    target.rangeMeters = rangeNm * kNauticalMileToMeters;
    return ComputeMissileReticleRadiusMils(zone, target, missile);
}

void ExpectBoundedNavigation(const hud::NavigationInputSample& navigation)
{
    EXPECT_TRUE(navigation.steerpointValid);
    EXPECT_GE(navigation.steerpointNumber, 1);
    EXPECT_LE(navigation.steerpointNumber, 9);
    EXPECT_TRUE(std::isfinite(navigation.distanceMeters));
    EXPECT_GE(navigation.distanceMeters, 0.0f);
    EXPECT_TRUE(std::isfinite(navigation.slantRangeMeters));
    EXPECT_GE(navigation.slantRangeMeters, navigation.distanceMeters);
    EXPECT_LE(std::fabs(navigation.relativeBearingRad), kPi + 1.0e-4f);
    EXPECT_LE(std::fabs(navigation.azimuthRad), kPi + 1.0e-4f);
    EXPECT_LE(std::fabs(navigation.elevationRad), 0.5f * kPi + 1.0e-4f);
    EXPECT_TRUE(std::isfinite(navigation.timeToGoSeconds));
    EXPECT_GE(navigation.timeToGoSeconds, 0.0f);
}

TEST(HudSimulationFactsTests, CalibratedAirspeedFollowsMachAndPressure)
{
    HudSimulation simulation;
    EXPECT_GT(simulation.Inputs().aircraft.calibratedAirspeedMps, 0.0f);

    SimulationControls controls;
    controls.environment.pressureHpa = 900.0f;
    simulation.SetSimulationControls(controls);
    simulation.Step();
    const hud::AircraftInputSample& aircraft = simulation.Inputs().aircraft;
    EXPECT_FLOAT_EQ(
        aircraft.calibratedAirspeedMps,
        hud_main::ComputeCalibratedAirspeedMps(aircraft.mach, 900.0f));
    EXPECT_NEAR(aircraft.altitudeLowSettingMeters, 152.4f, 1.0e-3f);
}

TEST(HudSimulationFactsTests, MaximumLoadFactorHoldsThePeakUntilReset)
{
    HudSimulation simulation;
    EXPECT_FLOAT_EQ(simulation.Inputs().aircraft.maximumNormalLoadFactor, 1.0f);

    SimulationControls controls;
    controls.pilot.pitchCommand = 1.0f;
    simulation.SetSimulationControls(controls);
    float peak = 1.0f;
    for (int tick = 0; tick < 3 * kTicksPerSecond; ++tick)
    {
        simulation.Step();
        peak = std::max(peak, simulation.Inputs().aircraft.normalLoadFactor);
    }
    ASSERT_GT(peak, 1.5f);
    simulation.SetSimulationControls(SimulationControls {});
    StepSeconds(simulation, 3);
    EXPECT_LT(simulation.Inputs().aircraft.normalLoadFactor, peak);
    EXPECT_FLOAT_EQ(simulation.Inputs().aircraft.maximumNormalLoadFactor, peak);

    simulation.Reset();
    EXPECT_FLOAT_EQ(simulation.Inputs().aircraft.maximumNormalLoadFactor, 1.0f);
}

TEST(HudSimulationFactsTests, RadarReticleFollowsTheAllowableSteeringErrorProfile)
{
    // Launch zone 20 / 12 / 4 / 2 NM: the middle of the no-escape zone is 8 NM.
    EXPECT_FLOAT_EQ(ReticleRadiusAt(30.0f, MissileType::Aim120C), 11.0f);
    EXPECT_FLOAT_EQ(ReticleRadiusAt(20.0f, MissileType::Aim120C), 11.0f);
    EXPECT_NEAR(ReticleRadiusAt(16.0f, MissileType::Aim120C), 33.5f, 1.0e-3f);
    EXPECT_NEAR(ReticleRadiusAt(12.0f, MissileType::Aim120C), 56.0f, 1.0e-3f);
    EXPECT_NEAR(ReticleRadiusAt(9.0f, MissileType::Aim120C), 56.0f, 1.0e-3f);
    EXPECT_NEAR(ReticleRadiusAt(5.0f, MissileType::Aim120C), 33.5f, 1.0e-3f);
    EXPECT_FLOAT_EQ(ReticleRadiusAt(2.0f, MissileType::Aim120C), 11.0f);
    EXPECT_FLOAT_EQ(ReticleRadiusAt(0.5f, MissileType::Aim120C), 11.0f);
}

TEST(HudSimulationFactsTests, ReticleStaysBoundedForDegenerateInputs)
{
    hud::TargetInputSample target;
    target.rangeMeters = 5.0f * kNauticalMileToMeters;
    EXPECT_FLOAT_EQ(
        ComputeMissileReticleRadiusMils(hud::LaunchZone {}, target, MissileType::Aim120C), 11.0f);
    EXPECT_FLOAT_EQ(ReticleRadiusAt(std::numeric_limits<float>::quiet_NaN(), MissileType::Aim120C), 11.0f);
    EXPECT_FLOAT_EQ(ReticleRadiusAt(std::numeric_limits<float>::infinity(), MissileType::Aim120C), 11.0f);

    // Collapsed zone limits must not divide by zero.
    hud::LaunchZone collapsed;
    collapsed.rmax1Nm = 6.0f;
    collapsed.rmax2Nm = 6.0f;
    collapsed.rmin2Nm = 4.0f;
    collapsed.rmin1Nm = 4.0f;
    const float radius = ComputeMissileReticleRadiusMils(collapsed, target, MissileType::Aim120C);
    EXPECT_GE(radius, 11.0f);
    EXPECT_LE(radius, 56.0f);
}

TEST(HudSimulationFactsTests, SelectedMissileDrivesGuidanceFamilyAndReticle)
{
    HudSimulation simulation;
    EXPECT_TRUE(simulation.Inputs().weapon.radarGuidedMissile);

    simulation.SelectMissile(MissileType::Aim9M);
    EXPECT_FALSE(simulation.Inputs().weapon.radarGuidedMissile);
    EXPECT_FLOAT_EQ(simulation.Inputs().weapon.missileReticleRadiusMils, 32.5f);
}

TEST(HudSimulationFactsTests, InitialSteerpointLiesTwelveMilesAheadOnTheGround)
{
    const HudSimulation simulation;
    const hud::HudInputSample& inputs = simulation.Inputs();
    const hud::NavigationInputSample& navigation = inputs.navigation;
    ExpectBoundedNavigation(navigation);
    EXPECT_EQ(navigation.steerpointNumber, 4);
    EXPECT_NEAR(navigation.distanceMeters, 12.0f * kNauticalMileToMeters, 1.0f);
    EXPECT_NEAR(navigation.relativeBearingRad, 0.0f, 1.0e-4f);
    EXPECT_NEAR(navigation.azimuthRad, 0.0f, 1.0e-4f);
    // Height 4572 m - 128 m over 22224 m, seen from a nose raised by 2 degrees.
    EXPECT_NEAR(navigation.elevationRad, -std::atan2(4444.0f, 22224.0f) - inputs.aircraft.pitchRad, 1.0e-3f);
    EXPECT_NEAR(navigation.timeToGoSeconds, navigation.distanceMeters / 221.21f, 0.1f);
}

TEST(HudSimulationFactsTests, SteerpointStaysFixedWhileTheAircraftTurns)
{
    HudSimulation simulation;
    SimulationControls controls;
    controls.pilot.rollCommand = 0.4f;
    controls.pilot.pitchCommand = 0.3f;
    simulation.SetSimulationControls(controls);
    StepSeconds(simulation, 2);
    controls.pilot.rollCommand = 0.0f;
    simulation.SetSimulationControls(controls);
    StepSeconds(simulation, 4);

    const hud::HudInputSample& inputs = simulation.Inputs();
    ExpectBoundedNavigation(inputs.navigation);
    EXPECT_EQ(inputs.navigation.steerpointNumber, 4);
    // Turning right moves the steerpoint to the left by the heading change.
    const float headingRad = std::remainder(inputs.aircraft.headingRad, 2.0f * kPi);
    ASSERT_GT(headingRad, 0.05f);
    ASSERT_LT(headingRad, 2.0f);
    EXPECT_NEAR(inputs.navigation.relativeBearingRad, -headingRad, 0.05f);
}

TEST(HudSimulationFactsTests, SteerpointSequencesWhenOverflown)
{
    HudSimulation simulation;
    float smallestDistanceMeters = simulation.Inputs().navigation.distanceMeters;
    int tick = 0;
    constexpr int kMaximumTicks = 200 * kTicksPerSecond;
    while (simulation.Inputs().navigation.steerpointNumber == 4 && tick < kMaximumTicks)
    {
        smallestDistanceMeters = std::min(smallestDistanceMeters, simulation.Inputs().navigation.distanceMeters);
        simulation.Step();
        ++tick;
    }

    ASSERT_LT(tick, kMaximumTicks);
    const hud::NavigationInputSample& navigation = simulation.Inputs().navigation;
    ExpectBoundedNavigation(navigation);
    EXPECT_EQ(navigation.steerpointNumber, 5);
    EXPECT_NEAR(smallestDistanceMeters, 0.5f * kNauticalMileToMeters, 20.0f);
    EXPECT_NEAR(navigation.distanceMeters, 12.0f * kNauticalMileToMeters, 1.0f);

    simulation.Reset();
    EXPECT_EQ(simulation.Inputs().navigation.steerpointNumber, 4);
}

TEST(HudSimulationFactsTests, CcrpPublishesTheSteerpointAsTargetAndCountsDownToRelease)
{
    HudSimulation simulation;
    simulation.SetSimulationControls(CcrpControls());
    simulation.Step();
    const hud::HudInputSample first = simulation.Inputs();
    EXPECT_TRUE(first.airGround.valid);
    EXPECT_TRUE(first.airGround.targetCueVisible);
    EXPECT_FALSE(first.airGround.solutionCueValid);
    EXPECT_FLOAT_EQ(first.airGround.targetAzimuthRad, first.navigation.azimuthRad);
    EXPECT_FLOAT_EQ(first.airGround.targetDepressionRad, -first.navigation.elevationRad);
    EXPECT_NEAR(first.airGround.steeringErrorRad, 0.0f, 1.0e-2f);
    // Release happens before the target is reached.
    EXPECT_GT(first.airGround.timeToReleaseSeconds, 0.0f);
    EXPECT_LT(first.airGround.timeToReleaseSeconds, first.airGround.timeToGoSeconds);

    float previousSeconds = first.airGround.timeToReleaseSeconds;
    int tick = 0;
    constexpr int kMaximumTicks = 100 * kTicksPerSecond;
    while (simulation.Inputs().airGround.timeToReleaseSeconds > 0.0f && tick < kMaximumTicks)
    {
        simulation.Step();
        ++tick;
        EXPECT_LT(simulation.Inputs().airGround.timeToReleaseSeconds, previousSeconds);
        previousSeconds = simulation.Inputs().airGround.timeToReleaseSeconds;
    }
    // At release the target is still ahead by the bomb range: about 30 s of fall at 290 m/s.
    ASSERT_LT(tick, kMaximumTicks);
    EXPECT_EQ(simulation.Inputs().navigation.steerpointNumber, 4);
    EXPECT_GT(simulation.Inputs().navigation.distanceMeters, 7000.0f);
}

TEST(HudSimulationFactsTests, CcrpTargetCueIsHiddenInOtherDeliveryModes)
{
    HudSimulation simulation;
    simulation.SetSimulationControls(CcrpControls());
    simulation.Step();
    ASSERT_TRUE(simulation.Inputs().airGround.targetCueVisible);

    SimulationControls controls = CcrpControls();
    controls.pilot.weaponMode = hud::HudWeaponMode::AirToGroundCcip;
    simulation.SetSimulationControls(controls);
    simulation.Step();
    EXPECT_TRUE(simulation.Inputs().airGround.valid);
    EXPECT_FALSE(simulation.Inputs().airGround.targetCueVisible);

    controls.pilot.masterMode = hud::HudMasterMode::Nav;
    controls.pilot.weaponMode = hud::HudWeaponMode::AirToGroundCcrp;
    simulation.SetSimulationControls(controls);
    simulation.Step();
    EXPECT_FALSE(simulation.Inputs().airGround.valid);
    EXPECT_FALSE(simulation.Inputs().airGround.targetCueVisible);
}

TEST(HudSimulationFactsTests, FactsStayFiniteAndBoundedDuringAggressiveManeuvers)
{
    HudSimulation simulation;
    SimulationControls controls = CcrpControls();
    controls.pilot.pitchCommand = 0.8f;
    controls.pilot.rollCommand = 0.9f;
    controls.environment.windSpeedKts = 80.0f;
    controls.environment.turbulenceIntensity = 1.0f;
    simulation.SetSimulationControls(controls);
    for (int tick = 0; tick < 60 * kTicksPerSecond; ++tick)
    {
        simulation.Step();
        const hud::HudInputSample& inputs = simulation.Inputs();
        ExpectBoundedNavigation(inputs.navigation);
        ASSERT_TRUE(std::isfinite(inputs.aircraft.calibratedAirspeedMps));
        ASSERT_TRUE(std::isfinite(inputs.aircraft.maximumNormalLoadFactor));
        ASSERT_LE(std::fabs(inputs.airGround.steeringErrorRad), kPi + 1.0e-4f);
        ASSERT_GE(inputs.airGround.timeToReleaseSeconds, 0.0f);
        ASSERT_LE(inputs.airGround.timeToReleaseSeconds, 99.0f);
        ASSERT_GE(inputs.weapon.missileReticleRadiusMils, 11.0f);
        ASSERT_LE(inputs.weapon.missileReticleRadiusMils, 56.0f);
    }
}
} // namespace
