/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#include "HudLayout.h"
#include "HudSpatialTransform.h"
#include "HudUi.h"
#include "hud/HudController.h"
#include "hud/HudProjection.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace
{
constexpr float kDegreesToRadians = 0.017453292519943295f;
constexpr float kFeetToMeters = 0.3048f;
constexpr float kKnotsToMetersPerSecond = 0.514444f;
constexpr float kNauticalMileToMeters = 1852.0f;
constexpr float kVerticalScaleHalfSpan = 0.36f;
constexpr float kHeadingScaleHalfSpan = 0.34f;
// Authored coordinates are rounded to four decimals.
constexpr float kAuthoredTolerance = 2.0e-4f;

float MilsToHudUnits(const float mils)
{
    return hud::ProjectPitchOffsetToHud(mils / (1000.0f * kDegreesToRadians)).y;
}

hud::HudInputSample LevelFlightSample(const float altitudeFeet, const float speedKts, const float mach)
{
    hud::HudInputSample input;
    input.aircraft.altitudeMeters = altitudeFeet * kFeetToMeters;
    input.aircraft.radioAltitudeMeters = altitudeFeet * kFeetToMeters;
    input.aircraft.northSpeedMps = speedKts * kKnotsToMetersPerSecond;
    input.aircraft.mach = mach;
    return input;
}

void ExpectWellFormedScale(const hud::HudMovingScale& scale, const float halfSpan, const float tickSpacing)
{
    EXPECT_TRUE(std::isfinite(scale.tickOffset));
    EXPECT_LE(std::fabs(scale.tickOffset), tickSpacing * 0.51f);
    for (const hud::HudScaleMark& mark : scale.marks)
    {
        EXPECT_TRUE(std::isfinite(mark.value));
        EXPECT_TRUE(std::isfinite(mark.offset));
        if (mark.visible)
        {
            EXPECT_LE(std::fabs(mark.offset), halfSpan);
        }
        else
        {
            EXPECT_FALSE(mark.labelVisible);
        }
    }
}

const hud::HudScaleMark* FindVisibleMark(const hud::HudMovingScale& scale, const float value)
{
    for (const hud::HudScaleMark& mark : scale.marks)
    {
        if (mark.visible && std::fabs(mark.value - value) < 0.01f)
        {
            return &mark;
        }
    }

    return nullptr;
}

std::string ReadHudAsset(const std::string& relativePath)
{
    const std::filesystem::path testFile = std::filesystem::path(__FILE__).lexically_normal();
    const std::filesystem::path asset =
        testFile.parent_path().parent_path().parent_path() / "examples" / "hud" / "assets" / relativePath;
    std::ifstream stream(asset);
    std::stringstream buffer;
    buffer << stream.rdbuf();
    return buffer.str();
}

std::string ReadPageJson()
{
    return ReadHudAsset("pages/hud.json");
}

// Reads a number of an authored primitive: the value of `key`, or one of the two
// coordinates when that value is a point.
float ReadAuthoredNumber(const std::string& content,
                         const std::string& elementId,
                         const std::string& key,
                         const std::size_t coordinate = 0U)
{
    const std::size_t idPosition = content.find("\"id\": \"" + elementId + "\"");
    const std::size_t keyPosition =
        idPosition == std::string::npos ? idPosition : content.find("\"" + key + "\"", idPosition);
    if (keyPosition == std::string::npos)
    {
        return std::numeric_limits<float>::quiet_NaN();
    }

    std::size_t position = content.find_first_not_of(" [\r\n", content.find(':', keyPosition) + 1U);
    if (coordinate > 0U)
    {
        position = content.find(',', position) + 1U;
    }
    return std::stof(content.substr(position));
}

// Reads one coordinate of the `start` point of an authored line primitive.
float ReadLineStart(const std::string& content, const std::string& elementId, const bool vertical)
{
    return ReadAuthoredNumber(content, elementId, "start", vertical ? 1U : 0U);
}

TEST(HudMovingScaleTests, MarksCarryRoundValuesAtTheirTrueOffset)
{
    const hud::HudFrame frame = hud::BuildHudFrame(LevelFlightSample(15050.0f, 430.0f, 0.68f));

    const hud::HudScaleMark* mark = FindVisibleMark(frame.airData.altitudeScale, 15500.0f);
    ASSERT_NE(mark, nullptr);
    EXPECT_NEAR(mark->offset, 4.5f * hud::detail::kVerticalScaleTickSpacingHudUnits, 1.0e-3f);
    EXPECT_TRUE(mark->labelVisible);
    // The 15,000 ft label would collide with the boxed value; its tick remains.
    const hud::HudScaleMark* nearIndex = FindVisibleMark(frame.airData.altitudeScale, 15000.0f);
    ASSERT_NE(nearIndex, nullptr);
    EXPECT_FALSE(nearIndex->labelVisible);
}

TEST(HudMovingScaleTests, HeadingMarksWrapAroundNorth)
{
    hud::HudInputSample input = LevelFlightSample(15000.0f, 430.0f, 0.68f);
    input.aircraft.headingRad = 357.0f * kDegreesToRadians;
    const hud::HudMovingScale scale = hud::BuildHudFrame(input).airData.headingScale;

    const hud::HudScaleMark* north = FindVisibleMark(scale, 0.0f);
    ASSERT_NE(north, nullptr);
    EXPECT_NEAR(north->offset, 0.06f, 1.0e-3f);
    EXPECT_NE(FindVisibleMark(scale, 350.0f), nullptr);
}

TEST(HudMovingScaleTests, LabeledMarksNeverShowNegativeSpeedOrAltitude)
{
    const hud::HudFrame frame = hud::BuildHudFrame(hud::HudInputSample {});
    for (const hud::HudMovingScale* scale : {&frame.airData.speedScale, &frame.airData.altitudeScale})
    {
        for (const hud::HudScaleMark& mark : scale->marks)
        {
            EXPECT_TRUE(mark.value >= 0.0f || !mark.visible);
        }
    }
}

TEST(HudMovingScaleTests, HostileInputsStayFiniteAndBounded)
{
    for (const float hostile : {std::numeric_limits<float>::quiet_NaN(),
                                std::numeric_limits<float>::infinity(),
                                -std::numeric_limits<float>::infinity(),
                                std::numeric_limits<float>::max(),
                                -1.0e30f})
    {
        SCOPED_TRACE(::testing::Message() << "hostile value " << hostile);
        hud::HudInputSample input;
        input.aircraft.altitudeMeters = hostile;
        input.aircraft.radioAltitudeMeters = hostile;
        input.aircraft.northSpeedMps = hostile;
        input.aircraft.mach = hostile;
        input.aircraft.headingRad = hostile;
        input.aircraft.downSpeedMps = hostile;
        input.weapon.masterMode = hud::HudMasterMode::AirToAir;
        input.weapon.weaponMode = hud::HudWeaponMode::AirToAirMissile;
        input.weapon.masterArm = true;
        input.weapon.missileInFlight = true;
        input.weapon.activeMissileTimeRemainingSeconds = hostile;
        input.weapon.selectedMissileTimeOfFlightSeconds = hostile;
        input.target.valid = true;
        input.target.altitudeMeters = hostile;
        input.target.rangeMeters = hostile;
        input.navigation.steerpointValid = true;
        input.navigation.steerpointNumber = std::numeric_limits<int>::max();
        input.navigation.steerpointRangeMeters = hostile;
        input.navigation.timeToSteerpointSeconds = hostile;
        input.navigation.steerpointAzimuthRad = hostile;
        input.navigation.steerpointElevationRad = hostile;

        const hud::HudFrame frame = hud::BuildHudFrame(input);
        ExpectWellFormedScale(
            frame.airData.speedScale,
            kVerticalScaleHalfSpan,
            hud::detail::kVerticalScaleTickSpacingHudUnits);
        ExpectWellFormedScale(
            frame.airData.altitudeScale,
            kVerticalScaleHalfSpan,
            hud::detail::kVerticalScaleTickSpacingHudUnits);
        ExpectWellFormedScale(
            frame.airData.headingScale,
            kHeadingScaleHalfSpan,
            hud::detail::kHeadingScaleTickSpacingHudUnits);
        EXPECT_TRUE(std::isfinite(frame.navigation.steerpointPosition.x));
        EXPECT_TRUE(std::isfinite(frame.navigation.steerpointPosition.y));

        EXPECT_TRUE(std::isfinite(frame.weapon.activeMissileTimeRemainingSeconds));
        EXPECT_TRUE(std::isfinite(frame.weapon.selectedMissileTimeOfFlightSeconds));

        // The text formatting layer must survive the same values.
        hud_ui::HudUi ui;
        ui.Initialize();
        const hud::HudController controller;
        controller.Populate(ui, input);
        EXPECT_LE(ui.HUD().rightStatus.SteerpointValue().GetText().size(), 6U);
        EXPECT_LE(ui.HUD().rightStatus.TimeValue().GetText().size(), 6U);
        EXPECT_LE(ui.HUD().altitudeTape.AltValue().GetText().size(), 6U);
        EXPECT_LE(ui.HUD().rightStatus.RangeValue().GetText().size(), 6U);
        EXPECT_LE(ui.HUD().targetAltitude.TargetAltitudeText().GetText().size(), 3U);
        EXPECT_LE(ui.HUD().speedTape.SpeedValue().GetText().size(), 5U);
    }
}

TEST(HudMovingScaleTests, AuthoredTickCombsMatchTheProjectionSpacing)
{
    const std::string page = ReadPageJson();
    ASSERT_FALSE(page.empty());
    for (const char* prefix : {"speed_tick_", "alt_tick_"})
    {
        SCOPED_TRACE(prefix);
        const float first = ReadLineStart(page, std::string(prefix) + "8", true);
        const float second = ReadLineStart(page, std::string(prefix) + "9", true);
        EXPECT_NEAR(second - first, hud::detail::kVerticalScaleTickSpacingHudUnits, 1.0e-4f);
    }
    const float first = ReadLineStart(page, "heading_tick_3", false);
    const float second = ReadLineStart(page, "heading_tick_4", false);
    EXPECT_NEAR(second - first, hud::detail::kHeadingScaleTickSpacingHudUnits, 1.0e-4f);
}

TEST(HudAirDataTests, CalibratedAirspeedFollowsTheStandardAtmosphere)
{
    // At sea level calibrated and true airspeed coincide.
    const hud::HudInputSample seaLevel = LevelFlightSample(0.0f, 330.73f, 0.5f);
    EXPECT_NEAR(hud::BuildAircraftStateForHud(seaLevel.aircraft).calibratedAirspeedKts, 330.7f, 1.0f);

    // M 0.80 at 30,000 ft is close to 303 KCAS in standard tables.
    const hud::HudInputSample cruise = LevelFlightSample(30000.0f, 471.0f, 0.80f);
    EXPECT_NEAR(hud::BuildAircraftStateForHud(cruise.aircraft).calibratedAirspeedKts, 303.0f, 3.0f);
}

TEST(HudReadabilityTests, HeadingLabelsDropTheUnitsDigitNotTheHundreds)
{
    hud_ui::HudUi ui;
    ui.Initialize();
    const hud::HudController controller;
    controller.Populate(ui, LevelFlightSample(15000.0f, 430.0f, 0.68f));

    hud_ui::HUDHeadingTapeReticle& tape = ui.HUD().headingTape;
    EXPECT_EQ(tape.HeadingValue().GetText(), "000");
    EXPECT_EQ(tape.HeadingLabel1().GetText(), "35");
    EXPECT_EQ(tape.HeadingLabel3().GetText(), "01");
}

TEST(HudReadabilityTests, AltitudeLetterNamesTheDisplayedSource)
{
    hud_ui::HudUi ui;
    ui.Initialize();
    const hud::HudController controller;
    controller.Populate(ui, LevelFlightSample(15046.0f, 430.0f, 0.68f));

    EXPECT_EQ(ui.HUD().altitudeTape.AltValue().GetText(), "15,050");
    EXPECT_EQ(ui.HUD().altitudeTape.AltMode().GetText(), "B");

    // Rounding to ten feet must not carry the readout past its five digits.
    controller.Populate(ui, LevelFlightSample(99996.0f, 430.0f, 0.68f));
    EXPECT_EQ(ui.HUD().altitudeTape.AltValue().GetText(), "99,990");
}

TEST(HudReadabilityTests, NavigationFieldsAreBlankWithoutASteerpoint)
{
    hud_ui::HudUi ui;
    ui.Initialize();
    const hud::HudController controller;
    hud::HudInputSample input = LevelFlightSample(15000.0f, 430.0f, 0.68f);
    controller.Populate(ui, input);
    EXPECT_FALSE(ui.HUD().steerpointCue.GetVisible());
    EXPECT_FALSE(ui.HUD().targetAltitude.GetVisible());
    EXPECT_TRUE(ui.HUD().rightStatus.RangeValue().GetText().empty());
    EXPECT_TRUE(ui.HUD().rightStatus.TimeValue().GetText().empty());
    EXPECT_TRUE(ui.HUD().rightStatus.SteerpointValue().GetText().empty());

    input.navigation.steerpointValid = true;
    input.navigation.steerpointNumber = 4;
    input.navigation.steerpointRangeMeters = 9.4f * kNauticalMileToMeters;
    input.navigation.timeToSteerpointSeconds = 76.0f;
    input.navigation.steerpointAzimuthRad = 3.0f * kDegreesToRadians;
    controller.Populate(ui, input);
    EXPECT_TRUE(ui.HUD().steerpointCue.GetVisible());
    EXPECT_FALSE(ui.HUD().steerpointLimitX.GetVisible());
    EXPECT_EQ(ui.HUD().rightStatus.RangeValue().GetText(), "B009.4");
    EXPECT_EQ(ui.HUD().rightStatus.TimeValue().GetText(), "001:16");
    EXPECT_EQ(ui.HUD().rightStatus.SteerpointValue().GetText(), "009>04");

    input.navigation.steerpointAzimuthRad = 40.0f * kDegreesToRadians;
    input.navigation.timeToSteerpointSeconds = -1.0f;
    controller.Populate(ui, input);
    EXPECT_TRUE(ui.HUD().steerpointLimitX.GetVisible());
    EXPECT_TRUE(ui.HUD().rightStatus.TimeValue().GetText().empty());
}

TEST(HudReadabilityTests, LaunchZoneMarksFollowTheirInput)
{
    hud::HudInputSample input = LevelFlightSample(15000.0f, 430.0f, 0.68f);
    input.weapon.masterMode = hud::HudMasterMode::AirToAir;
    input.weapon.weaponMode = hud::HudWeaponMode::AirToAirMissile;
    input.weapon.masterArm = true;
    input.weapon.selectedWeaponQuantity = 1;
    input.weapon.launchZone.rmax1Nm = 20.0f;
    input.weapon.launchZone.rmax2Nm = 15.0f;
    input.weapon.launchZone.rmin2Nm = 4.0f;
    input.weapon.launchZone.rmin1Nm = 2.0f;
    input.target.valid = true;
    input.target.rangeMeters = 10.0f * kNauticalMileToMeters;

    const hud::HudWeaponFrame weapon = hud::BuildHudFrame(input).weapon;
    EXPECT_NEAR(weapon.rangeCuePosition.y, 0.0f, 1.0e-4f);
    EXPECT_NEAR(weapon.launchZoneRmax2Y, 0.1225f, 1.0e-4f);
    EXPECT_LT(weapon.launchZoneRmin2Y, weapon.launchZoneRmax2Y);
    EXPECT_LT(weapon.launchZoneRmin1Y, weapon.launchZoneRmin2Y);

    hud_ui::HudUi ui;
    ui.Initialize();
    const hud::HudController controller;
    controller.Populate(ui, input);
    EXPECT_FLOAT_EQ(ui.HUD().dynamicLaunchZone.DlzRmax2().GetPosition().y, weapon.launchZoneRmax2Y);
    EXPECT_FLOAT_EQ(ui.HUD().dynamicLaunchZone.DlzRmin2().GetPosition().y, weapon.launchZoneRmin2Y);
    EXPECT_FLOAT_EQ(ui.HUD().dynamicLaunchZone.DlzRmin1().GetPosition().y, weapon.launchZoneRmin1Y);
    EXPECT_EQ(ui.HUD().rightStatus.RangeValue().GetText(), "F010.0");
}

TEST(HudReadabilityTests, CenteredIlsBarsCrossOnTheFlightPathMarker)
{
    hud::HudInputSample input = LevelFlightSample(3000.0f, 160.0f, 0.25f);
    input.aircraft.pitchRad = 6.0f * kDegreesToRadians;
    input.approach.landingModeActive = true;
    input.ils.powered = true;
    input.ils.selected = true;
    input.ils.signalValid = true;

    const hud::HudFrame frame = hud::BuildHudFrame(input);
    ASSERT_LT(frame.attitude.fpmPosition.y, 0.5f);
    EXPECT_FLOAT_EQ(frame.ils.localizerBarPosition.x, frame.attitude.fpmPosition.x);
    EXPECT_FLOAT_EQ(frame.ils.glideslopeBarPosition.y, frame.attitude.fpmPosition.y);

    // The steering cue shares the scale of the bars.
    input.ils.commandSteeringActive = true;
    input.ils.localizerDeviationDots = 1.0f;
    input.ils.glideslopeDeviationDots = -1.0f;
    const hud::HudIlsFrame deviated = hud::BuildHudFrame(input).ils;
    EXPECT_FLOAT_EQ(deviated.commandSteeringPosition.x, deviated.localizerBarPosition.x);
    EXPECT_FLOAT_EQ(deviated.commandSteeringPosition.y, deviated.glideslopeBarPosition.y);

    input.ils.glideslopeDeviationDots = 0.0f;
    input.approach.flightPathMarkerAvailable = false;
    EXPECT_FLOAT_EQ(hud::BuildHudFrame(input).ils.glideslopeBarPosition.y, 0.0f);
}

TEST(HudAttitudeTests, HorizonBanksLikeTheEarthSeenFromTheBody)
{
    // The horizon line and the body-axis projection used by the flight-path
    // marker are two paths to the same picture: a point of the earth's horizon
    // must fall on the drawn line, on both sides and for both bank directions.
    for (const float rollDegrees : {-40.0f, -15.0f, 15.0f, 40.0f})
    {
        hud::HudInputSample input;
        input.aircraft.rollRad = rollDegrees * kDegreesToRadians;
        input.aircraft.pitchRad = 3.0f * kDegreesToRadians;
        const hud::HudAttitudeFrame attitude = hud::BuildHudFrame(input).attitude;
        const float lineRadians = attitude.trueHorizonRotationDegrees * kDegreesToRadians;
        for (const float azimuthDegrees : {-5.0f, 5.0f})
        {
            SCOPED_TRACE(::testing::Message() << "roll " << rollDegrees << " azimuth " << azimuthDegrees);
            const float azimuthRad = azimuthDegrees * kDegreesToRadians;
            const hud::detail::BodyAngularDirection direction = hud::detail::ResolveBodyAngularDirection(
                input.aircraft,
                hud::detail::NedVector {std::cos(azimuthRad), std::sin(azimuthRad), 0.0f},
                0.001f);
            ASSERT_TRUE(direction.valid);
            const hud::HudVec2 point =
                hud::ProjectBoresightAngularOffsetToHud(direction.azimuthRad, direction.elevationRad).position;
            const float offsetX = point.x - attitude.trueHorizonPosition.x;
            const float offsetY = point.y - attitude.trueHorizonPosition.y;
            const float distanceToLine = -offsetX * std::sin(lineRadians) + offsetY * std::cos(lineRadians);
            EXPECT_NEAR(distanceToLine, 0.0f, 0.01f);
        }
        EXPECT_FLOAT_EQ(attitude.bankAngleIndicatorRotationDegrees, rollDegrees);

        // The other earth-referenced symbols share the same rotation.
        input.approach.landingModeActive = true;
        input.weapon.masterMode = hud::HudMasterMode::AirToAir;
        input.weapon.masterArm = true;
        input.target.valid = true;
        const hud::HudFrame frame = hud::BuildHudFrame(input);
        const hud::HudVec2 landingLine = frame.approach.minusTwoPointFivePitchLinePosition;
        EXPECT_GT(landingLine.x * std::sin(lineRadians), 0.0f);
        EXPECT_LT(landingLine.y, attitude.trueHorizonPosition.y);
        EXPECT_LT(attitude.zenithPosition.x * std::sin(lineRadians), 0.0f);
        hud_ui::HudUi ui;
        ui.Initialize();
        const hud::HudController controller;
        controller.Populate(ui, input);
        EXPECT_FLOAT_EQ(ui.HUD().landingPitchLine.GetRotationDegrees(), rollDegrees);
        EXPECT_FLOAT_EQ(ui.HUD().attackSteeringCue.GetRotationDegrees(), rollDegrees);
        EXPECT_FLOAT_EQ(ui.HUD().bankPointer.GetRotationDegrees(), rollDegrees);
        EXPECT_FLOAT_EQ(ui.HUD().bankAngleIndicator.GetRotationDegrees(), 0.0f);
        EXPECT_FLOAT_EQ(attitude.ladderRotationDegrees, attitude.trueHorizonRotationDegrees);
    }
}

TEST(HudAttitudeTests, EquivalentAttitudeBeyondVerticalDrawsTheSameHorizon)
{
    // Pitch 175 with roll 20 is the attitude pitch 5, roll -160, half a turn away.
    hud::HudInputSample folded;
    folded.aircraft.pitchRad = 175.0f * kDegreesToRadians;
    folded.aircraft.rollRad = 20.0f * kDegreesToRadians;
    hud::HudInputSample direct;
    direct.aircraft.pitchRad = 5.0f * kDegreesToRadians;
    direct.aircraft.rollRad = -160.0f * kDegreesToRadians;
    const hud::HudAttitudeFrame first = hud::BuildHudFrame(folded).attitude;
    const hud::HudAttitudeFrame second = hud::BuildHudFrame(direct).attitude;
    EXPECT_NEAR(first.ladderRotationDegrees, second.ladderRotationDegrees, 1.0e-3f);
    EXPECT_NEAR(first.ladderPosition.x, second.ladderPosition.x, 1.0e-4f);
    EXPECT_NEAR(first.ladderPosition.y, second.ladderPosition.y, 1.0e-4f);
}

TEST(HudAttitudeTests, OneHorizonAlwaysCrossesTheWindow)
{
    constexpr float windowHalfWidth = 0.52f;
    constexpr float windowHalfHeight = 0.98f;
    for (int rollDegrees = -180; rollDegrees <= 180; rollDegrees += 5)
    {
        for (int pitchDegrees = -85; pitchDegrees <= 85; pitchDegrees += 5)
        {
            SCOPED_TRACE(::testing::Message() << "roll " << rollDegrees << " pitch " << pitchDegrees);
            hud::HudInputSample input;
            input.aircraft.rollRad = static_cast<float>(rollDegrees) * kDegreesToRadians;
            input.aircraft.pitchRad = static_cast<float>(pitchDegrees) * kDegreesToRadians;
            const hud::HudAttitudeFrame attitude = hud::BuildHudFrame(input).attitude;
            ASSERT_NE(attitude.trueHorizonVisible, attitude.ghostHorizonVisible);

            // Walk along the authored half length and measure what the window shows.
            const float rotation = attitude.trueHorizonRotationDegrees * kDegreesToRadians;
            const hud::HudVec2 center =
                attitude.trueHorizonVisible ? attitude.trueHorizonPosition : attitude.ghostHorizonPosition;
            constexpr float stepLength = 0.01f;
            int visibleSteps = 0;
            for (int step = -220; step <= 220; ++step)
            {
                const float along = static_cast<float>(step) * stepLength;
                const bool inside =
                    std::fabs(center.x + along * std::cos(rotation)) <= windowHalfWidth &&
                    std::fabs(center.y + along * std::sin(rotation)) <= windowHalfHeight;
                visibleSteps += inside ? 1 : 0;
            }
            EXPECT_GT(static_cast<float>(visibleSteps) * stepLength, 0.15f);
        }
    }
}

TEST(HudReadabilityTests, SteeringCueKeepsMovingBelowTheBoresight)
{
    hud::HudInputSample input = LevelFlightSample(15000.0f, 430.0f, 0.68f);
    input.weapon.masterMode = hud::HudMasterMode::AirToAir;
    input.weapon.weaponMode = hud::HudWeaponMode::AirToAirMissile;
    input.weapon.masterArm = true;
    input.target.valid = true;
    input.target.elevationRad = -5.0f * kDegreesToRadians;
    const float upper = hud::BuildHudFrame(input).weapon.attackSteeringCuePosition.y;
    input.target.elevationRad = -12.0f * kDegreesToRadians;
    EXPECT_LT(hud::BuildHudFrame(input).weapon.attackSteeringCuePosition.y, upper - 0.1f);
}

TEST(HudReadabilityTests, StrafeTrackNeverRisesAboveTheBoresight)
{
    hud::HudInputSample input = LevelFlightSample(5000.0f, 430.0f, 0.68f);
    input.weapon.masterMode = hud::HudMasterMode::AirToGround;
    input.weapon.weaponMode = hud::HudWeaponMode::AirToGroundStrafe;
    input.weapon.gunMode = hud::HudGunMode::Strafe;
    input.weapon.masterArm = true;
    input.weapon.gunRoundsRemaining = 510;
    input.airGround.valid = true;
    for (const float depressionRad : {0.010f, 0.020f, 0.040f})
    {
        input.airGround.pipperDepressionRad = depressionRad;
        EXPECT_LE(
            hud::BuildHudFrame(input).gun.bulletTrackEndPosition.y,
            hud::HudConformalProjection().boresightPosition.y);
    }
}

TEST(HudReadabilityTests, BankScaleStaysFiftyMilsBelowTheFieldOfViewCenter)
{
    hud::HudInputSample input = LevelFlightSample(3000.0f, 160.0f, 0.25f);
    EXPECT_NEAR(hud::BuildHudFrame(input).attitude.bankAngleIndicatorPosition.y, -MilsToHudUnits(50.0f), 1.0e-4f);
    input.approach.landingModeActive = true;
    EXPECT_NEAR(hud::BuildHudFrame(input).attitude.bankAngleIndicatorPosition.y, -MilsToHudUnits(50.0f), 1.0e-4f);
}

TEST(HudAttitudeTests, BankPointerLeavesTheScaleBeyondFortyFiveDegrees)
{
    hud::HudInputSample input = LevelFlightSample(15000.0f, 430.0f, 0.68f);
    for (const float side : {-1.0f, 1.0f})
    {
        input.aircraft.rollRad = side * 44.0f * kDegreesToRadians;
        EXPECT_TRUE(hud::BuildHudFrame(input).attitude.bankPointerVisible);
        input.aircraft.rollRad = side * 46.0f * kDegreesToRadians;
        EXPECT_FALSE(hud::BuildHudFrame(input).attitude.bankPointerVisible);
    }
}

TEST(HudAttitudeTests, GhostHorizonLiesEightDegreesFromTheCenterOnTheSideOfTheHorizon)
{
    const float radius = hud::ProjectPitchOffsetToHud(8.0f).y;
    hud::HudInputSample input = LevelFlightSample(15000.0f, 430.0f, 0.68f);
    input.aircraft.pitchRad = 40.0f * kDegreesToRadians;
    hud::HudAttitudeFrame attitude = hud::BuildHudFrame(input).attitude;
    ASSERT_TRUE(attitude.ghostHorizonVisible);
    EXPECT_NEAR(attitude.ghostHorizonPosition.y, -radius, 1.0e-4f);
    input.aircraft.pitchRad = -20.0f * kDegreesToRadians;
    attitude = hud::BuildHudFrame(input).attitude;
    ASSERT_TRUE(attitude.ghostHorizonVisible);
    EXPECT_NEAR(attitude.ghostHorizonPosition.y, radius, 1.0e-4f);
}

TEST(HudAssetTests, ReticlesHaveTheirMilliradianSizes)
{
    const std::string marker = ReadHudAsset("reticles/hud_fpm.json");
    EXPECT_NEAR(ReadAuthoredNumber(marker, "fpm_body", "radius"), MilsToHudUnits(5.0f), kAuthoredTolerance);
    EXPECT_NEAR(ReadAuthoredNumber(marker, "fpm_right", "end"), MilsToHudUnits(15.0f), kAuthoredTolerance);
    EXPECT_NEAR(ReadAuthoredNumber(marker, "fpm_tail", "end", 1U), MilsToHudUnits(10.0f), kAuthoredTolerance);

    const std::string ladder = ReadHudAsset("reticles/hud_pitch_ladder.json");
    EXPECT_NEAR(
        ReadAuthoredNumber(ladder, "p5_right", "end") - ReadAuthoredNumber(ladder, "p5_right", "start"),
        MilsToHudUnits(25.0f),
        kAuthoredTolerance);

    const std::string cross = ReadHudAsset("reticles/hud_boresight.json");
    EXPECT_NEAR(ReadAuthoredNumber(cross, "cross_right", "end"), MilsToHudUnits(7.5f), kAuthoredTolerance);
    const std::string pipper = ReadHudAsset("reticles/hud_ccip_pipper.json");
    EXPECT_NEAR(ReadAuthoredNumber(pipper, "ccip_pipper_circle", "radius"), MilsToHudUnits(6.0f), kAuthoredTolerance);
    const std::string steering = ReadHudAsset("reticles/hud_ils_command_steering.json");
    EXPECT_NEAR(ReadAuthoredNumber(steering, "cmd_circle", "radius"), MilsToHudUnits(3.0f), kAuthoredTolerance);

    const std::string strafe = ReadHudAsset("reticles/hud_strafe_reticle.json");
    EXPECT_NEAR(ReadAuthoredNumber(strafe, "strafe_outer_50mr", "radius"), MilsToHudUnits(25.0f), kAuthoredTolerance);

    const std::string page = ReadPageJson();
    EXPECT_NEAR(ReadAuthoredNumber(page, "td_box", "width"), MilsToHudUnits(25.0f), kAuthoredTolerance);
    EXPECT_NEAR(ReadAuthoredNumber(page, "bank_tick_0", "start", 1U), -MilsToHudUnits(70.0f), kAuthoredTolerance);
}

TEST(HudAttitudeTests, LandingPitchLineKeepsItsAngleOrLeavesTheGlass)
{
    hud::HudInputSample input = LevelFlightSample(1000.0f, 150.0f, 0.23f);
    input.approach.landingModeActive = true;
    input.aircraft.pitchRad = 8.0f * kDegreesToRadians;
    const hud::HudApproachFrame approach = hud::BuildHudFrame(input).approach;
    EXPECT_TRUE(approach.minusTwoPointFivePitchLineVisible);
    EXPECT_NEAR(approach.minusTwoPointFivePitchLinePosition.y, 0.82f + hud::ProjectPitchOffsetToHud(-10.5f).y, 1.0e-4f);

    input.aircraft.pitchRad = 22.0f * kDegreesToRadians;
    EXPECT_FALSE(hud::BuildHudFrame(input).approach.minusTwoPointFivePitchLineVisible);
}

TEST(HudReadabilityTests, ScaleHandlesFollowTheFrame)
{
    hud_ui::HudUi ui;
    ui.Initialize();
    const hud::HudController controller;
    hud::HudInputSample input = LevelFlightSample(15050.0f, 430.0f, 0.68f);
    input.aircraft.headingRad = 6.0f * kDegreesToRadians;
    controller.Populate(ui, input);

    const hud::HudAirDataFrame airData = hud::BuildHudFrame(input).airData;
    hud_ui::HUDMockupPage& page = ui.HUD();
    // Ticks above the index carry higher values, so a value 50 ft above a tick
    // puts that tick below the index.
    EXPECT_NEAR(
        std::fabs(airData.altitudeScale.tickOffset),
        0.5f * hud::detail::kVerticalScaleTickSpacingHudUnits,
        1.0e-3f);
    EXPECT_NEAR(airData.headingScale.tickOffset, -1.0f / 5.0f * hud::detail::kHeadingScaleTickSpacingHudUnits, 1.0e-3f);
    EXPECT_FLOAT_EQ(page.speedTicks.GetPosition().y, airData.speedScale.tickOffset);
    EXPECT_FLOAT_EQ(page.altitudeTicks.GetPosition().y, airData.altitudeScale.tickOffset);
    EXPECT_FLOAT_EQ(page.headingTicks.GetPosition().x, airData.headingScale.tickOffset);

    EXPECT_FLOAT_EQ(page.speedTape.SpeedMark3().GetPosition().y, airData.speedScale.marks[3].offset);
    EXPECT_FLOAT_EQ(page.speedTape.SpeedLabel3().GetPosition().y, airData.speedScale.marks[3].offset);
    EXPECT_LT(page.speedTape.SpeedLabel3().GetPosition().x, 0.0f);
    EXPECT_FLOAT_EQ(page.altitudeTape.AltMark3().GetPosition().y, airData.altitudeScale.marks[3].offset);
    EXPECT_FLOAT_EQ(page.altitudeTape.AltLabel3().GetPosition().y, airData.altitudeScale.marks[3].offset);
    EXPECT_GT(page.altitudeTape.AltLabel3().GetPosition().x, 0.0f);
    EXPECT_EQ(page.altitudeTape.AltLabel3().GetText(), "15,5");
    EXPECT_FLOAT_EQ(page.headingTape.HeadingMark3().GetPosition().x, airData.headingScale.marks[3].offset);
    // 0.68 M at 15,050 ft is about 345 KCAS, well below the 430 kt true airspeed.
    EXPECT_EQ(page.speedTape.SpeedLabel2().GetText(), "35");
    EXPECT_NEAR(std::stof(std::string(page.speedTape.SpeedValue().GetText())), 345.0f, 3.0f);

    input.approach.landingModeActive = true;
    controller.Populate(ui, input);
    EXPECT_FLOAT_EQ(page.headingTape.GetPosition().y, page.headingTicks.GetPosition().y);
    EXPECT_FLOAT_EQ(page.headingTape.GetPosition().y, page.headingLadderMask.GetPosition().y);
    EXPECT_GT(page.headingTape.GetPosition().y, 0.5f);
}

TEST(HudReadabilityTests, LowRadarAltitudeUsesFineAltitudeSpacing)
{
    hud::HudInputSample input = LevelFlightSample(5000.0f, 430.0f, 0.68f);
    EXPECT_FALSE(hud::BuildHudFrame(input).airData.fineAltitudeScale);
    EXPECT_NE(FindVisibleMark(hud::BuildHudFrame(input).airData.altitudeScale, 5500.0f), nullptr);

    input.aircraft.radioAltitudeMeters = 300.0f;
    EXPECT_TRUE(hud::BuildHudFrame(input).airData.fineAltitudeScale);
    EXPECT_FALSE(hud::BuildHudFrame(input).approach.fineAltitudeScale);
    EXPECT_NE(FindVisibleMark(hud::BuildHudFrame(input).airData.altitudeScale, 5100.0f), nullptr);
}

struct ModeTextCase
{
    hud::HudMasterMode masterMode = hud::HudMasterMode::Nav;
    hud::HudWeaponMode weaponMode = hud::HudWeaponMode::None;
    bool ilsActive = false;
    std::string expectedMode {};
    std::string expectedWeapon {};
};

TEST(HudReadabilityTests, ModeTextNamesThePresentationInUse)
{
    using hud::HudMasterMode;
    using hud::HudWeaponMode;
    const std::vector<ModeTextCase> cases {
        {HudMasterMode::Nav, HudWeaponMode::None, false, "NAV", ""},
        {HudMasterMode::Nav, HudWeaponMode::AirToGroundCcip, false, "NAV", ""},
        {HudMasterMode::Landing, HudWeaponMode::None, false, "LDG", ""},
        {HudMasterMode::Landing, HudWeaponMode::AirToAirGun, true, "ILS", ""},
        {HudMasterMode::Nav, HudWeaponMode::None, true, "ILS", ""},
        {HudMasterMode::AirToAir, HudWeaponMode::AirToAirMissile, true, "A-A", "MSL 2"},
        {HudMasterMode::AirToAir, HudWeaponMode::AirToAirGun, false, "EEGS", "510 GUN"},
        {HudMasterMode::AirToGround, HudWeaponMode::AirToGroundCcip, true, "CCIP", ""},
        {HudMasterMode::AirToGround, HudWeaponMode::AirToGroundStrafe, false, "STRF", "510 GUN"}};

    // One UI instance runs through every case, so a stale text would show.
    hud_ui::HudUi ui;
    ui.Initialize();
    const hud::HudController controller;
    for (const ModeTextCase& expectation : cases)
    {
        SCOPED_TRACE(expectation.expectedMode + " / " + expectation.expectedWeapon);
        hud::HudInputSample input = LevelFlightSample(15000.0f, 430.0f, 0.68f);
        input.weapon.masterMode = expectation.masterMode;
        input.weapon.weaponMode = expectation.weaponMode;
        input.weapon.selectedWeaponLabel = "MSL";
        input.weapon.selectedWeaponQuantity = 2;
        input.weapon.gunRoundsRemaining = 510;
        input.approach.landingModeActive = expectation.ilsActive;
        input.ils.powered = expectation.ilsActive;
        input.ils.selected = expectation.ilsActive;
        input.ils.signalValid = expectation.ilsActive;
        controller.Populate(ui, input);
        EXPECT_EQ(ui.HUD().leftStatus.ModeValue().GetText(), expectation.expectedMode);
        EXPECT_EQ(ui.HUD().leftStatus.WeaponValue().GetText(), expectation.expectedWeapon);
        EXPECT_TRUE(ui.HUD().leftStatus.ArmValue().GetText().empty());
    }

    hud::HudInputSample armed = LevelFlightSample(15000.0f, 430.0f, 0.68f);
    armed.weapon.masterArm = true;
    controller.Populate(ui, armed);
    EXPECT_EQ(ui.HUD().leftStatus.ArmValue().GetText(), "ARM");
    armed.weapon.simulateMode = true;
    controller.Populate(ui, armed);
    EXPECT_EQ(ui.HUD().leftStatus.ArmValue().GetText(), "SIM");
}

TEST(HudReadabilityTests, EnergyCueSlidesBesideTheLeftWing)
{
    hud::HudInputSample input = LevelFlightSample(15000.0f, 430.0f, 0.68f);
    input.aircraft.specificEnergyRateMps = 30.0f;
    const hud::HudFrame gaining = hud::BuildHudFrame(input);
    EXPECT_TRUE(gaining.airData.energyChevronUpVisible);
    EXPECT_LT(gaining.airData.energyChevronUpPosition.x, gaining.attitude.fpmPosition.x);
    EXPECT_GT(gaining.airData.energyChevronUpPosition.y, gaining.attitude.fpmPosition.y);

    input.aircraft.specificEnergyRateMps = -30.0f;
    const hud::HudFrame losing = hud::BuildHudFrame(input);
    EXPECT_TRUE(losing.airData.energyChevronDownVisible);
    EXPECT_LT(losing.airData.energyChevronDownPosition.y, losing.attitude.fpmPosition.y);
}

TEST(HudContractTests, PositionalInitializationOfFrameStructsIsUnchanged)
{
    const hud::AircraftState state {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 430.0f, 0.65f, 15000.0f, 14500.0f};
    EXPECT_FLOAT_EQ(state.mach, 0.65f);
    EXPECT_FLOAT_EQ(state.altitudeFeet, 15000.0f);
    EXPECT_FLOAT_EQ(state.radarAltitudeFeet, 14500.0f);

    // Aggregates list their fields in declaration order: added ones come last.
    const hud::HudWeaponFrame weapon {
        true, true, {}, false, {}, false, false, {}, 1.0f, true, true, true, {}, false, true, {}, {}, 12.0f, true, 7.0f};
    EXPECT_FLOAT_EQ(weapon.selectedMissileTimeOfFlightSeconds, 12.0f);
    EXPECT_FLOAT_EQ(weapon.activeMissileTimeRemainingSeconds, 7.0f);
}

TEST(HudReadabilityTests, AirToGroundRangesAreInNauticalMiles)
{
    hud_ui::HudUi ui;
    ui.Initialize();
    const hud::HudController controller;
    hud::HudInputSample input = LevelFlightSample(15000.0f, 430.0f, 0.68f);
    input.weapon.masterMode = hud::HudMasterMode::AirToGround;
    input.weapon.masterArm = true;
    input.weapon.gunRoundsRemaining = 510;
    input.airGround.valid = true;
    input.airGround.slantRangeMeters = 3.9f * kNauticalMileToMeters;

    input.weapon.weaponMode = hud::HudWeaponMode::AirToGroundCcip;
    controller.Populate(ui, input);
    EXPECT_EQ(ui.HUD().rightStatus.RangeValue().GetText(), "F003.9");
    input.weapon.weaponMode = hud::HudWeaponMode::AirToGroundStrafe;
    input.weapon.gunMode = hud::HudGunMode::Strafe;
    controller.Populate(ui, input);
    EXPECT_EQ(ui.HUD().rightStatus.RangeValue().GetText(), "F003.9");
}

TEST(HudReadabilityTests, FunnelWallsFlareInsteadOfFormingAStraightV)
{
    hud::HudInputSample input = LevelFlightSample(15000.0f, 430.0f, 0.68f);
    input.weapon.masterMode = hud::HudMasterMode::AirToAir;
    input.weapon.weaponMode = hud::HudWeaponMode::AirToAirGun;
    input.weapon.gunMode = hud::HudGunMode::Eegs;
    input.weapon.masterArm = true;
    input.weapon.gunRoundsRemaining = 510;
    for (std::size_t index = 0U; index < input.gunTrajectory.points.size(); ++index)
    {
        const float fraction =
            static_cast<float>(index) / static_cast<float>(input.gunTrajectory.points.size() - 1U);
        hud::GunTrajectoryPointNed& point = input.gunTrajectory.points[index];
        point.northMeters = (600.0f + 2400.0f * fraction) * kFeetToMeters;
        point.downMeters = 1.0f + 6.0f * fraction * fraction;
        point.valid = true;
    }

    const hud::HudGunFrame gun = hud::BuildHudFrame(input).gun;
    ASSERT_TRUE(gun.eegsFunnelVisible);
    const auto gapAt = [&gun](const std::size_t index)
    {
        return gun.eegsFunnelRightControlPoints[index].x - gun.eegsFunnelLeftControlPoints[index].x;
    };
    EXPECT_LT(gapAt(2U), 0.45f * (gapAt(0U) + gapAt(4U)));
    for (std::size_t index = 1U; index < gun.eegsFunnelLeftControlPoints.size(); ++index)
    {
        EXPECT_LT(gapAt(index), gapAt(index - 1U));
    }
    // A flat trajectory still draws a funnel long enough to read.
    EXPECT_GT(
        gun.eegsFunnelLeftControlPoints.front().y - gun.eegsFunnelLeftControlPoints.back().y,
        MilsToHudUnits(90.0f));
}
} // namespace
