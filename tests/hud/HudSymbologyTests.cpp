/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief Tests of the HUD scales, horizon direction, steering cues and read-outs.
 */

#include "HudScales.h"
#include "HudSpatialTransform.h"
#include "HudUi.h"
#include "hud/HudController.h"
#include "hud/HudProjection.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

namespace
{
using hud::BuildHudFrame;
using hud::HudFrame;
using hud::HudInputSample;
using hud::HudMasterMode;
using hud::HudScaleMark;
using hud::HudWeaponMode;

constexpr float kDegreesToRadians = 0.017453292519943295f;
constexpr float kFeetToMeters = 0.3048f;
constexpr float kKnotsToMetersPerSecond = 0.514444444f;
constexpr float kNauticalMileToMeters = 1852.0f;
constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
constexpr float kInfinity = std::numeric_limits<float>::infinity();

/** Level flight at 400 knots over the ground, heading north. */
HudInputSample LevelFlight()
{
    HudInputSample input;
    input.aircraft.northSpeedMps = 400.0f * kKnotsToMetersPerSecond;
    input.aircraft.altitudeMeters = 15000.0f * kFeetToMeters;
    return input;
}

HudInputSample ReleasePointDelivery()
{
    HudInputSample input = LevelFlight();
    input.weapon.masterMode = HudMasterMode::AirToGround;
    input.weapon.weaponMode = HudWeaponMode::AirToGroundCcrp;
    input.weapon.masterArm = true;
    input.airGround.valid = true;
    input.airGround.targetCueVisible = true;
    input.airGround.targetDepressionRad = 10.0f * kDegreesToRadians;
    return input;
}

/** HUD position of a point of the real horizon, computed by the 3-2-1 rotation alone. */
hud::HudVec2 ProjectHorizonPoint(const HudInputSample& input, const float bearingDegrees)
{
    const float bearing = bearingDegrees * kDegreesToRadians;
    const hud::detail::BodyAngularDirection direction = hud::detail::ResolveBodyAngularDirection(
        input.aircraft,
        hud::detail::NedVector {std::cos(bearing), std::sin(bearing), 0.0f},
        0.0f);
    EXPECT_TRUE(direction.valid);
    return hud::ProjectBoresightAngularOffsetToHud(direction.azimuthRad, direction.elevationRad).position;
}

const HudScaleMark* FindMark(const hud::HudMovingScale& scale, const int value)
{
    for (const HudScaleMark& mark : scale.marks)
    {
        if (mark.visible && mark.value == value)
        {
            return &mark;
        }
    }
    return nullptr;
}

TEST(HudHorizonTests, DrawnHorizonLiesOnTheRealHorizonInEveryBank)
{
    for (const float rollDegrees : {-50.0f, -20.0f, 0.0f, 15.0f, 45.0f})
    {
        SCOPED_TRACE(rollDegrees);
        HudInputSample input = LevelFlight();
        input.aircraft.rollRad = rollDegrees * kDegreesToRadians;
        input.aircraft.pitchRad = 4.0f * kDegreesToRadians;

        const hud::HudAttitudeFrame attitude = BuildHudFrame(input).attitude;
        ASSERT_TRUE(attitude.trueHorizonVisible);
        const float rotation = attitude.trueHorizonRotationDegrees * kDegreesToRadians;
        for (const float bearingDegrees : {-4.0f, 4.0f})
        {
            const hud::HudVec2 real = ProjectHorizonPoint(input, bearingDegrees);
            // Distance from the real horizon point to the drawn line.
            const float distance =
                -(real.x - attitude.trueHorizonPosition.x) * std::sin(rotation) +
                (real.y - attitude.trueHorizonPosition.y) * std::cos(rotation);
            EXPECT_NEAR(distance, 0.0f, 0.004f);
        }
    }
}

TEST(HudHorizonTests, RightBankRaisesTheRightEndOfTheHorizonAndMovesTheCaretRight)
{
    HudInputSample input = LevelFlight();
    input.aircraft.rollRad = 30.0f * kDegreesToRadians;

    const hud::HudAttitudeFrame attitude = BuildHudFrame(input).attitude;
    EXPECT_NEAR(attitude.trueHorizonRotationDegrees, 30.0f, 1.0e-3f);
    EXPECT_NEAR(attitude.ladderRotationDegrees, 30.0f, 1.0e-3f);
    // The caret is authored at the bottom of the roll scale: a positive rotation moves it right.
    EXPECT_NEAR(attitude.rollCaretRotationDegrees, 30.0f, 1.0e-3f);

    input.aircraft.rollRad = -70.0f * kDegreesToRadians;
    EXPECT_FLOAT_EQ(BuildHudFrame(input).attitude.rollCaretRotationDegrees, -45.0f);
}

TEST(HudHorizonTests, GhostHorizonReplacesTheHorizonOnlyOutsideTheGlass)
{
    for (int pitchDegrees = -80; pitchDegrees <= 80; pitchDegrees += 5)
    {
        SCOPED_TRACE(pitchDegrees);
        HudInputSample input = LevelFlight();
        input.aircraft.pitchRad = static_cast<float>(pitchDegrees) * kDegreesToRadians;
        const hud::HudAttitudeFrame attitude = BuildHudFrame(input).attitude;
        EXPECT_NE(attitude.trueHorizonVisible, attitude.ghostHorizonVisible);
        // 8 degrees from the middle of the glass, which is 7.5 degrees below the boresight.
        EXPECT_NEAR(std::fabs(attitude.ghostHorizonPosition.y + 0.5f), 8.0f / 15.0f, 1.0e-4f);
        if (attitude.ghostHorizonVisible)
        {
            EXPECT_EQ(attitude.ghostHorizonPosition.y > -0.5f, pitchDegrees < 0);
        }
    }
}

TEST(HudScaleTests, AirspeedMarksSlideAgainstTheIndex)
{
    const hud::HudMovingScale scale = hud::detail::BuildSpeedScale(362.0f);
    const HudScaleMark* mark350 = FindMark(scale, 35);
    const HudScaleMark* mark400 = FindMark(scale, 40);
    ASSERT_NE(mark350, nullptr);
    ASSERT_NE(mark400, nullptr);
    // 10 knots are 0.032 units: 350 is 1.2 ticks below the index, 400 is 3.8 above it.
    EXPECT_NEAR(mark350->offset, -1.2f * 0.032f, 1.0e-5f);
    EXPECT_NEAR(mark400->offset, 3.8f * 0.032f, 1.0e-5f);
    EXPECT_NEAR(scale.tickOffset, -0.2f * 0.032f, 1.0e-5f);

    for (const HudScaleMark& mark : hud::detail::BuildSpeedScale(40.0f).marks)
    {
        EXPECT_TRUE(!mark.visible || mark.value >= 0);
    }
}

TEST(HudScaleTests, ApproachExpandsTheAltitudeScaleFiveTimes)
{
    const hud::HudMovingScale coarseScale = hud::detail::BuildAltitudeScale(1480.0f, false);
    const hud::HudMovingScale fineScale = hud::detail::BuildAltitudeScale(1480.0f, true);
    const HudScaleMark* coarseMark = FindMark(coarseScale, 1500);
    const HudScaleMark* fineMark = FindMark(fineScale, 1500);
    ASSERT_NE(coarseMark, nullptr);
    ASSERT_NE(fineMark, nullptr);
    EXPECT_NEAR(fineMark->offset, 5.0f * coarseMark->offset, 1.0e-5f);
    // Marks every 100 feet on approach, every 500 feet otherwise.
    EXPECT_NE(FindMark(fineScale, 1400), nullptr);
    EXPECT_EQ(FindMark(coarseScale, 1400), nullptr);
}

TEST(HudScaleTests, HeadingMarksWrapThroughNorth)
{
    const hud::HudMovingScale scale = hud::detail::BuildHeadingScale(355.0f);
    const HudScaleMark* mark350 = FindMark(scale, 35);
    const HudScaleMark* markNorth = FindMark(scale, 0);
    ASSERT_NE(mark350, nullptr);
    ASSERT_NE(markNorth, nullptr);
    EXPECT_LT(mark350->offset, 0.0f);
    EXPECT_GT(markNorth->offset, 0.0f);
    EXPECT_NEAR(markNorth->offset, -mark350->offset, 1.0e-5f);
}

TEST(HudScaleTests, ExtremeValuesStayFiniteAndBounded)
{
    for (const float value : {kNaN, kInfinity, -kInfinity, 3.0e38f, -3.0e38f, 1.0e9f, 0.0f})
    {
        SCOPED_TRACE(value);
        const std::array<hud::HudMovingScale, 3> scales {
            hud::detail::BuildSpeedScale(value),
            hud::detail::BuildAltitudeScale(value, true),
            hud::detail::BuildHeadingScale(value)};
        for (const hud::HudMovingScale& scale : scales)
        {
            EXPECT_TRUE(std::isfinite(scale.tickOffset));
            EXPECT_LE(std::fabs(scale.tickOffset), 0.056f);
            EXPECT_TRUE(std::isfinite(scale.zeroOffset));
            for (const HudScaleMark& mark : scale.marks)
            {
                EXPECT_TRUE(std::isfinite(mark.offset));
            }
        }
        const hud::HudLaunchZoneScale zoneScale = hud::detail::BuildLaunchZoneScale(
            hud::LaunchZone {}, std::isfinite(value) ? std::fabs(value) : 0.0f);
        EXPECT_TRUE(std::isfinite(zoneScale.targetRangeOffset));
        EXPECT_LE(std::fabs(zoneScale.targetRangeOffset), 0.2201f);
    }
}

TEST(HudScaleTests, LaunchZoneFollowsTheMissileInsteadOfAFixedDrawing)
{
    const hud::LaunchZone zone {20.0f, 12.0f, 4.0f, 1.0f, false, false};
    const hud::HudLaunchZoneScale expanded = hud::detail::BuildLaunchZoneScale(zone, 21.0f);
    EXPECT_TRUE(expanded.expanded);
    EXPECT_NEAR(expanded.topRangeNm, 22.0f, 1.0e-4f);
    EXPECT_GT(expanded.targetRangeOffset, expanded.rmax1Offset);
    EXPECT_GT(expanded.rmax1Offset, expanded.rmax2Offset);
    EXPECT_GT(expanded.rmax2Offset, expanded.rmin2Offset);
    EXPECT_GT(expanded.rmin2Offset, expanded.rmin1Offset);

    const hud::HudLaunchZoneScale radarScale = hud::detail::BuildLaunchZoneScale(zone, 35.0f);
    EXPECT_FALSE(radarScale.expanded);
    EXPECT_FLOAT_EQ(radarScale.topRangeNm, 40.0f);
    EXPECT_LT(radarScale.rmax1Offset, expanded.rmax1Offset);
}

TEST(HudSteeringTests, GreatCircleCueLeadsTowardTheSteerpoint)
{
    HudInputSample input = LevelFlight();
    input.navigation.steerpointValid = true;
    input.navigation.relativeBearingRad = 90.0f * kDegreesToRadians;
    const HudFrame right = BuildHudFrame(input);
    ASSERT_TRUE(right.navigation.greatCircleCueVisible);
    EXPECT_GT(right.navigation.greatCircleCuePosition.x, right.attitude.fpmPosition.x);
    // The line is authored upward: a clockwise quarter turn makes it point right.
    EXPECT_NEAR(right.navigation.greatCircleCueRotationDegrees, -90.0f, 1.0e-3f);

    input.navigation.relativeBearingRad = 0.0f;
    const HudFrame ahead = BuildHudFrame(input);
    EXPECT_NEAR(ahead.navigation.greatCircleCuePosition.x, ahead.attitude.fpmPosition.x, 1.0e-5f);

    input.weapon.masterMode = HudMasterMode::AirToAir;
    const HudFrame airToAir = BuildHudFrame(input);
    EXPECT_FALSE(airToAir.navigation.greatCircleCueVisible);
    EXPECT_FALSE(airToAir.navigation.steerpointVisible);
}

TEST(HudSteeringTests, ReleaseCueReachesTheFlightPathMarkerAtRelease)
{
    HudInputSample input = ReleasePointDelivery();
    float previousDistance = std::numeric_limits<float>::max();
    for (const float seconds : {10.0f, 6.0f, 2.0f, 0.01f})
    {
        SCOPED_TRACE(seconds);
        input.airGround.timeToReleaseSeconds = seconds;
        const HudFrame frame = BuildHudFrame(input);
        ASSERT_TRUE(frame.airGround.releaseCueVisible);
        const float distance = frame.airGround.releaseCuePosition.y - frame.attitude.fpmPosition.y;
        EXPECT_GE(distance, 0.0f);
        EXPECT_LT(distance, previousDistance);
        previousDistance = distance;
    }
    EXPECT_LT(previousDistance, 0.001f);

    for (const float seconds : {0.0f, -1.0f, 10.5f, kNaN})
    {
        SCOPED_TRACE(seconds);
        input.airGround.timeToReleaseSeconds = seconds;
        EXPECT_FALSE(BuildHudFrame(input).airGround.releaseCueVisible);
    }
}

TEST(HudSteeringTests, SteeringLineStaysParallelToTheLocalVertical)
{
    HudInputSample input = ReleasePointDelivery();
    input.aircraft.rollRad = 25.0f * kDegreesToRadians;
    input.airGround.steeringErrorRad = 2.0f * kDegreesToRadians;
    const HudFrame frame = BuildHudFrame(input);
    const hud::HudVec2 top = frame.airGround.steeringLineTop;
    const hud::HudVec2 bottom = frame.airGround.steeringLineBottom;
    const float horizonRotation = frame.attitude.trueHorizonRotationDegrees * kDegreesToRadians;
    const float alongHorizon =
        (top.x - bottom.x) * std::cos(horizonRotation) + (top.y - bottom.y) * std::sin(horizonRotation);
    EXPECT_NEAR(alongHorizon, 0.0f, 1.0e-4f);
}

TEST(HudSteeringTests, TargetOutsideTheGlassIsReplacedByTheLocatorLine)
{
    HudInputSample input = ReleasePointDelivery();
    input.airGround.targetAzimuthRad = 30.0f * kDegreesToRadians;
    input.airGround.targetDepressionRad = 0.0f;
    const hud::HudAirGroundFrame outside = BuildHudFrame(input).airGround;
    EXPECT_FALSE(outside.ccrpTargetVisible);
    ASSERT_TRUE(outside.targetLocator.visible);
    // Clockwise quarter turn: the target is on the right.
    EXPECT_NEAR(outside.targetLocator.rotationDegrees, -90.0f, 1.0e-2f);
    EXPECT_NEAR(outside.targetLocator.angleDegrees, 30.0f, 1.0e-2f);

    input.airGround.targetAzimuthRad = 0.0f;
    const hud::HudAirGroundFrame inside = BuildHudFrame(input).airGround;
    EXPECT_TRUE(inside.ccrpTargetVisible);
    EXPECT_FALSE(inside.targetLocator.visible);
}

TEST(HudSteeringTests, IlsBarsCrossOnTheFlightPathMarkerWhenCentered)
{
    HudInputSample input = LevelFlight();
    input.aircraft.pitchRad = 9.0f * kDegreesToRadians;
    input.weapon.masterMode = HudMasterMode::Landing;
    input.ils.powered = true;
    input.ils.selected = true;
    input.ils.signalValid = true;
    const HudFrame centered = BuildHudFrame(input);
    EXPECT_NEAR(centered.ils.localizerBarPosition.x, centered.attitude.fpmPosition.x, 1.0e-6f);
    EXPECT_NEAR(centered.ils.glideslopeBarPosition.y, centered.attitude.fpmPosition.y, 1.0e-6f);

    input.ils.localizerDeviationDots = 1.0f;
    input.ils.glideslopeDeviationDots = -1.0f;
    const HudFrame deviated = BuildHudFrame(input);
    EXPECT_GT(deviated.ils.localizerBarPosition.x, deviated.attitude.fpmPosition.x);
    EXPECT_LT(deviated.ils.glideslopeBarPosition.y, deviated.attitude.fpmPosition.y);
}

TEST(HudReadoutTests, UnavailableDataAreBlankInsteadOfPlaceholders)
{
    hud_ui::HudUi ui;
    ui.Initialize();
    const hud::HudController controller;
    controller.Populate(ui, LevelFlight());

    EXPECT_EQ(ui.HUD().rightStatus.RangeValue().GetText(), "");
    EXPECT_EQ(ui.HUD().rightStatus.TimeValue().GetText(), "");
    EXPECT_EQ(ui.HUD().rightStatus.SteerpointValue().GetText(), "");
    EXPECT_EQ(ui.HUD().rightStatus.AltitudeLowValue().GetText(), "");
    EXPECT_EQ(ui.HUD().leftStatus.MaxGValue().GetText(), "");
    EXPECT_FALSE(ui.HUD().steerpointDiamond.GetVisible());
    EXPECT_FALSE(ui.HUD().greatCircleSteeringCue.GetVisible());
}

TEST(HudReadoutTests, SpeedLetterTellsAirspeedFromInertialSpeed)
{
    hud_ui::HudUi ui;
    ui.Initialize();
    const hud::HudController controller;
    HudInputSample input = LevelFlight();
    controller.Populate(ui, input);
    EXPECT_EQ(ui.HUD().airDataLabels.SpeedKind().GetText(), "G");
    EXPECT_EQ(ui.HUD().speedReadout.SpeedValue().GetText(), "400");

    input.aircraft.calibratedAirspeedMps = 320.0f * kKnotsToMetersPerSecond;
    controller.Populate(ui, input);
    EXPECT_EQ(ui.HUD().airDataLabels.SpeedKind().GetText(), "C");
    EXPECT_EQ(ui.HUD().speedReadout.SpeedValue().GetText(), "320");
}

TEST(HudReadoutTests, NavigationBlockUsesTheSteerpointSolution)
{
    hud_ui::HudUi ui;
    ui.Initialize();
    const hud::HudController controller;
    HudInputSample input = LevelFlight();
    input.navigation.steerpointValid = true;
    input.navigation.steerpointNumber = 7;
    input.navigation.distanceMeters = 12.0f * kNauticalMileToMeters;
    input.navigation.slantRangeMeters = 12.4f * kNauticalMileToMeters;
    input.navigation.timeToGoSeconds = 98.0f;
    controller.Populate(ui, input);
    EXPECT_EQ(ui.HUD().rightStatus.RangeValue().GetText(), "B012.4");
    EXPECT_EQ(ui.HUD().rightStatus.TimeValue().GetText(), "001:38");
    EXPECT_EQ(ui.HUD().rightStatus.SteerpointValue().GetText(), "012>07");
    EXPECT_EQ(ui.HUD().altitudeReadout.AltitudeValue().GetText(), "15,000");

    input.navigation.slantRangeMeters = 4800.0f * kFeetToMeters;
    controller.Populate(ui, input);
    EXPECT_EQ(ui.HUD().rightStatus.RangeValue().GetText(), "B 048");
}

TEST(HudReadoutTests, HeadingLabelsAreTensOfDegrees)
{
    hud_ui::HudUi ui;
    ui.Initialize();
    const hud::HudController controller;
    HudInputSample input = LevelFlight();
    input.aircraft.headingRad = 45.0f * kDegreesToRadians;
    controller.Populate(ui, input);
    EXPECT_EQ(ui.HUD().headingReadout.HeadingValue().GetText(), "045");
    const std::vector<std::string> labels {
        std::string(ui.HUD().headingMarks.Mark1Label().GetText()),
        std::string(ui.HUD().headingMarks.Mark2Label().GetText()),
        std::string(ui.HUD().headingMarks.Mark3Label().GetText())};
    // 045 lies between two marks; std::lround picks the upper one as the middle mark.
    EXPECT_EQ(labels, (std::vector<std::string> {"04", "05", "06"}));
}

TEST(HudReadoutTests, HostileInputNeverProducesNonFiniteCuesOrOversizedText)
{
    hud_ui::HudUi ui;
    ui.Initialize();
    const hud::HudController controller;
    constexpr std::size_t kLongestReadout = 12U;
    for (const float hostile : {kNaN, kInfinity, -kInfinity, 3.0e38f, -3.0e38f})
    {
        for (const HudWeaponMode mode : {HudWeaponMode::None,
                                         HudWeaponMode::AirToAirMissile,
                                         HudWeaponMode::AirToGroundCcip,
                                         HudWeaponMode::AirToGroundCcrp})
        {
            SCOPED_TRACE(::testing::Message() << hostile << " mode " << static_cast<int>(mode));
            HudInputSample input = LevelFlight();
            input.weapon.weaponMode = mode;
            input.weapon.masterMode = mode == HudWeaponMode::None ? HudMasterMode::Nav
                : mode == HudWeaponMode::AirToAirMissile          ? HudMasterMode::AirToAir
                                                                  : HudMasterMode::AirToGround;
            input.weapon.masterArm = true;
            input.weapon.radarGuidedMissile = true;
            input.weapon.missileReticleRadiusMils = hostile;
            input.target.valid = true;
            input.target.rangeMeters = hostile;
            input.target.closingSpeedMps = hostile;
            input.target.aspectRad = hostile;
            input.target.altitudeMeters = hostile;
            input.aircraft.calibratedAirspeedMps = hostile;
            input.aircraft.maximumNormalLoadFactor = hostile;
            input.aircraft.altitudeLowSettingMeters = hostile;
            input.aircraft.normalLoadFactor = hostile;
            input.aircraft.altitudeMeters = hostile;
            input.aircraft.mach = hostile;
            input.airGround.valid = true;
            input.airGround.targetCueVisible = true;
            input.airGround.targetAzimuthRad = hostile;
            input.airGround.targetDepressionRad = hostile;
            input.airGround.steeringErrorRad = hostile;
            input.airGround.timeToReleaseSeconds = hostile;
            input.airGround.slantRangeMeters = hostile;
            input.navigation.steerpointValid = true;
            input.navigation.steerpointNumber = 3;
            input.navigation.distanceMeters = hostile;
            input.navigation.slantRangeMeters = hostile;
            input.navigation.relativeBearingRad = hostile;
            input.navigation.azimuthRad = hostile;
            input.navigation.elevationRad = hostile;
            input.navigation.timeToGoSeconds = hostile;

            const HudFrame frame = BuildHudFrame(input);
            for (const hud::HudVec2 position : {frame.weapon.missileCirclePosition,
                                                frame.weapon.targetAspectPosition,
                                                frame.weapon.attackSteeringCuePosition,
                                                frame.weapon.targetLocator.anglePosition,
                                                frame.airGround.steeringLineTop,
                                                frame.airGround.releaseCuePosition,
                                                frame.airGround.targetLocator.anglePosition,
                                                frame.airGround.bombFallLineEnd,
                                                frame.navigation.steerpointPosition,
                                                frame.navigation.greatCircleCuePosition})
            {
                EXPECT_TRUE(std::isfinite(position.x));
                EXPECT_TRUE(std::isfinite(position.y));
            }
            EXPECT_TRUE(std::isfinite(frame.weapon.missileCircleRadius));
            EXPECT_TRUE(std::isfinite(frame.weapon.closureKts));
            EXPECT_TRUE(std::isfinite(frame.weapon.targetAspectRotationDegrees));

            controller.Populate(ui, input);
            for (const std::string_view text : {ui.HUD().speedReadout.SpeedValue().GetText(),
                                                ui.HUD().altitudeReadout.AltitudeValue().GetText(),
                                                ui.HUD().airDataLabels.LoadFactorValue().GetText(),
                                                ui.HUD().leftStatus.MachValue().GetText(),
                                                ui.HUD().leftStatus.MaxGValue().GetText(),
                                                ui.HUD().rightStatus.RangeValue().GetText(),
                                                ui.HUD().rightStatus.TimeValue().GetText(),
                                                ui.HUD().rightStatus.SteerpointValue().GetText(),
                                                ui.HUD().rightStatus.AltitudeLowValue().GetText()})
            {
                EXPECT_LE(text.size(), kLongestReadout) << text;
                EXPECT_EQ(text.find("nan"), std::string_view::npos) << text;
                EXPECT_EQ(text.find("inf"), std::string_view::npos) << text;
            }
        }
    }
}
} // namespace
