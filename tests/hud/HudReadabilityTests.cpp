/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#include "HudLayout.h"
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
constexpr float kHeadingScaleHalfSpan = 0.30f;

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

std::string ReadPageJson()
{
    const std::filesystem::path testFile = std::filesystem::path(__FILE__).lexically_normal();
    const std::filesystem::path page =
        testFile.parent_path().parent_path().parent_path() / "examples" / "hud" / "assets" / "pages" / "hud.json";
    std::ifstream stream(page);
    std::stringstream buffer;
    buffer << stream.rdbuf();
    return buffer.str();
}

// Reads one coordinate of the `start` point of an authored line primitive.
float ReadLineStart(const std::string& content, const std::string& elementId, const bool vertical)
{
    const std::size_t idPosition = content.find("\"id\": \"" + elementId + "\"");
    if (idPosition == std::string::npos)
    {
        return std::numeric_limits<float>::quiet_NaN();
    }

    const std::size_t openBracket = content.find('[', content.find("\"start\"", idPosition));
    const std::size_t comma = content.find(',', openBracket);
    return std::stof(content.substr((vertical ? comma : openBracket) + 1U));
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

TEST(HudMovingScaleTests, ScalesNeverShowNegativeSpeedOrAltitude)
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

        // The text formatting layer must survive the same values.
        hud_ui::HudUi ui;
        ui.Initialize();
        const hud::HudController controller;
        controller.Populate(ui, input);
        EXPECT_LE(ui.HUD().rightStatus.SteerpointValue().GetText().size(), 6U);
        EXPECT_LE(ui.HUD().rightStatus.TimeValue().GetText().size(), 6U);
        EXPECT_LE(ui.HUD().altitudeTape.AltValue().GetText().size(), 7U);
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
    input.weapon.launchZone.rmax2Nm = 10.0f;
    input.weapon.launchZone.rmin2Nm = 4.0f;
    input.weapon.launchZone.rmin1Nm = 2.0f;
    input.target.valid = true;
    input.target.rangeMeters = 10.0f * kNauticalMileToMeters;

    const hud::HudWeaponFrame weapon = hud::BuildHudFrame(input).weapon;
    EXPECT_NEAR(weapon.rangeCuePosition.y, weapon.launchZoneRmax2Y, 1.0e-4f);
    EXPECT_NEAR(weapon.launchZoneRmax2Y, 0.0f, 1.0e-4f);
    EXPECT_LT(weapon.launchZoneRmin2Y, weapon.launchZoneRmax2Y);
    EXPECT_LT(weapon.launchZoneRmin1Y, weapon.launchZoneRmin2Y);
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
    ASSERT_LT(frame.attitude.fpmPosition.y, -0.1f);
    EXPECT_FLOAT_EQ(frame.ils.localizerBarPosition.x, frame.attitude.fpmPosition.x);
    EXPECT_FLOAT_EQ(frame.ils.glideslopeBarPosition.y, frame.attitude.fpmPosition.y);

    input.approach.flightPathMarkerAvailable = false;
    EXPECT_FLOAT_EQ(hud::BuildHudFrame(input).ils.glideslopeBarPosition.y, 0.0f);
}

TEST(HudReadabilityTests, HeadingTapeLeavesTheLowerGlassToAirToGroundSymbols)
{
    hud::HudInputSample input = LevelFlightSample(5000.0f, 430.0f, 0.68f);
    EXPECT_FALSE(hud::BuildHudFrame(input).approach.headingTapeShiftedUp);
    input.weapon.masterMode = hud::HudMasterMode::AirToGround;
    EXPECT_TRUE(hud::BuildHudFrame(input).approach.headingTapeShiftedUp);
}
} // namespace
