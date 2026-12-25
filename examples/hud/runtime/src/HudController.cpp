/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief Implementation of the HUD generated-UI adapter.
 */

#include "hud/HudController.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "HudUi.h"
#include "HudLayout.h"
#include "HudSpatialTransform.h"
#include "mfd/model/Types.h"

namespace hud
{
namespace
{
constexpr mfd::ColorRgba kHudGreen {51, 255, 136, 255};
constexpr mfd::ColorRgba kHudBright {123, 255, 180, 255};
// Authored radius of hud_ccip_pipper, where the bomb fall line stops.
constexpr float kCcipPipperRadiusHudUnits = 0.0275f;
constexpr float kUpperHeadingTapeOffsetY = 1.22f;
constexpr float kMaximumDisplayedRangeNm = 999.0f;
constexpr float kMaximumDisplayedCountdownSeconds = 999.0f;
constexpr float kFeetPerNauticalMile = 6076.12f;
constexpr float kMaximumDisplayedTimeSeconds = 999.0f * 60.0f + 59.0f;

// Formatting helpers keep text-generation policy local to the controller. The
// simulation still owns physics and units; this file only chooses HUD captions.
std::string FormatInteger(const float value)
{
    char buffer[24] {};
    std::snprintf(buffer, sizeof(buffer), "%d", static_cast<int>(std::lround(value)));
    return buffer;
}

std::string FormatSignedDecimal(const char* prefix, const float value, const int precision)
{
    char buffer[32] {};
    if (precision == 0)
    {
        std::snprintf(buffer, sizeof(buffer), "%s%+d", prefix, static_cast<int>(std::lround(value)));
    }
    else
    {
        std::snprintf(buffer, sizeof(buffer), "%s%+0.*f", prefix, precision, value);
    }
    return buffer;
}

std::string FormatFixedDecimal(const float value, const int precision)
{
    char buffer[32] {};
    std::snprintf(buffer, sizeof(buffer), "%0.*f", precision, value);
    return buffer;
}

// Altitudes are rounded to ten feet so the last digit stays readable, and use a
// thousands separator like the reference captures.
std::string FormatAltitudeFeet(const float altitudeFeet)
{
    const float bounded = std::clamp(altitudeFeet, 0.0f, detail::kMaximumDisplayedAltitudeFeet);
    const int rounded = static_cast<int>(std::lround(bounded / 10.0f)) * 10;
    char buffer[24] {};
    if (rounded >= 1000)
    {
        std::snprintf(buffer, sizeof(buffer), "%d,%03d", rounded / 1000, rounded % 1000);
    }
    else
    {
        std::snprintf(buffer, sizeof(buffer), "%d", rounded);
    }
    return buffer;
}

// Speed and heading labels drop the units digit: 450 reads "45", 350 reads "35".
std::string FormatTensLabel(const float value)
{
    char buffer[16] {};
    std::snprintf(buffer, sizeof(buffer), "%02d", static_cast<int>(std::lround(value / 10.0f)));
    return buffer;
}

// Altitude labels show thousands and hundreds: 15500 reads "15,5".
std::string FormatAltitudeLabel(const float altitudeFeet)
{
    const int hundreds = static_cast<int>(std::lround(altitudeFeet / 100.0f));
    char buffer[16] {};
    std::snprintf(buffer, sizeof(buffer), "%02d,%d", hundreds / 10, hundreds % 10);
    return buffer;
}

std::string FormatMinutesSeconds(const float seconds)
{
    const int total = static_cast<int>(std::clamp(seconds, 0.0f, kMaximumDisplayedTimeSeconds));
    char buffer[24] {};
    std::snprintf(buffer, sizeof(buffer), "%03d:%02d", total / 60, total % 60);
    return buffer;
}

std::string FormatRadarAltitude(const AircraftState& aircraft, const bool visible)
{
    if (!visible)
    {
        // Real HUDs blank or mark radar altitude when the cue is unreliable.
        return "R ----";
    }

    return "R " + FormatAltitudeFeet(aircraft.radarAltitudeFeet);
}

const char* MasterModeCaption(const HudMasterMode mode) noexcept
{
    switch (mode)
    {
    case HudMasterMode::Nav:
        return "NAV";
    case HudMasterMode::AirToAir:
        return "A-A";
    case HudMasterMode::AirToGround:
        return "A-G";
    case HudMasterMode::Landing:
        return "LDG";
    }

    return "NAV";
}

bool WeaponModeMatchesMasterMode(const WeaponInputSample& weapon) noexcept
{
    switch (weapon.weaponMode)
    {
    case HudWeaponMode::None:
        return true;
    case HudWeaponMode::AirToAirMissile:
    case HudWeaponMode::AirToAirGun:
        return weapon.masterMode == HudMasterMode::AirToAir;
    case HudWeaponMode::AirToGroundCcip:
    case HudWeaponMode::AirToGroundStrafe:
        return weapon.masterMode == HudMasterMode::AirToGround;
    }

    return false;
}

// Names the selected weapon presentation first, then the ILS, then the master
// mode. A weapon mode left over from another master mode is ignored.
const char* ModeCaption(const HudInputSample& input, const HudFrame& frame) noexcept
{
    const WeaponInputSample& weapon = input.weapon;
    if (WeaponModeMatchesMasterMode(weapon))
    {
        switch (weapon.weaponMode)
        {
        case HudWeaponMode::AirToAirGun:
            return "EEGS";
        case HudWeaponMode::AirToGroundCcip:
            return "CCIP";
        case HudWeaponMode::AirToGroundStrafe:
            return "STRF";
        case HudWeaponMode::AirToAirMissile:
        case HudWeaponMode::None:
            break;
        }
    }

    const bool weaponMasterMode = weapon.masterMode == HudMasterMode::AirToAir ||
        weapon.masterMode == HudMasterMode::AirToGround;
    if (!weaponMasterMode && frame.approach.landingVisible && frame.ils.barsVisible)
    {
        return "ILS";
    }

    return MasterModeCaption(weapon.masterMode);
}

const char* ArmStateCaption(const WeaponInputSample& weapon) noexcept
{
    if (weapon.simulateMode)
    {
        return "SIM";
    }

    return weapon.masterArm ? "ARM" : "";
}

std::string FormatWeaponInventoryText(const WeaponInputSample& weapon)
{
    if (!WeaponModeMatchesMasterMode(weapon))
    {
        return "";
    }

    switch (weapon.weaponMode)
    {
    case HudWeaponMode::AirToAirMissile:
        // The label is an avionics-resolved fact; the HUD does not know which
        // concrete missile type the aircraft carries.
        return weapon.selectedWeaponLabel + ' ' + std::to_string(weapon.selectedWeaponQuantity);
    case HudWeaponMode::AirToAirGun:
    case HudWeaponMode::AirToGroundStrafe:
        return std::to_string(std::max(weapon.gunRoundsRemaining, 0)) + " GUN";
    case HudWeaponMode::None:
    case HudWeaponMode::AirToGroundCcip:
        return "";
    }

    return "";
}

std::string FormatRangeNm(const char prefix, const float rangeNm)
{
    char buffer[24] {};
    std::snprintf(
        buffer,
        sizeof(buffer),
        "%c%05.1f",
        prefix,
        static_cast<double>(std::clamp(rangeNm, 0.0f, kMaximumDisplayedRangeNm)));
    return buffer;
}

// Every range of this field is in nautical miles, whatever the mode.
std::string FormatRangeText(const TargetState& target, const HudInputSample& input, const HudFrame& frame)
{
    if (frame.airGround.ccipVisible)
    {
        return FormatRangeNm('F', frame.airGround.slantRangeFeet / kFeetPerNauticalMile);
    }

    if (frame.gun.strafeVisible)
    {
        return FormatRangeNm('F', frame.gun.strafeSlantRangeFeet / kFeetPerNauticalMile);
    }

    if (input.weapon.masterMode == HudMasterMode::AirToAir && target.valid)
    {
        return FormatRangeNm('F', target.rangeNm);
    }

    // A blank field is honest; a frozen example value is not.
    return frame.navigation.steerpointVisible ? FormatRangeNm('B', frame.navigation.steerpointRangeNm) : "";
}

int BoundedWholeSeconds(const float seconds) noexcept
{
    return static_cast<int>(std::ceil(std::clamp(seconds, 0.0f, kMaximumDisplayedCountdownSeconds)));
}

std::string FormatTimingText(const HudFrame& frame, const HudInputSample& input)
{
    if (input.weapon.weaponMode == HudWeaponMode::AirToGroundCcip && frame.airGround.ccipVisible)
    {
        return frame.airGround.timeToReleaseSeconds > 0.0f
            ? FormatMinutesSeconds(frame.airGround.timeToReleaseSeconds)
            : "REL --";
    }

    if (!frame.weapon.airToAirVisible)
    {
        // Launch timing is meaningless outside the missile presentation: show
        // the time to the steerpoint when there is one, and nothing otherwise.
        return frame.navigation.timeToSteerpointVisible
            ? FormatMinutesSeconds(frame.navigation.timeToSteerpointSeconds)
            : "";
    }

    char buffer[32] {};
    if (frame.weapon.missileInFlight)
    {
        std::snprintf(
            buffer,
            sizeof(buffer),
            "T%03d",
            BoundedWholeSeconds(frame.weapon.activeMissileTimeRemainingSeconds));
    }
    else
    {
        std::snprintf(
            buffer,
            sizeof(buffer),
            "A%02d",
            BoundedWholeSeconds(frame.weapon.selectedMissileTimeOfFlightSeconds));
    }
    return buffer;
}

// Distance in nautical miles, then the steerpoint number.
std::string FormatSteerpointText(const HudNavigationFrame& navigation)
{
    if (!navigation.steerpointVisible)
    {
        return "";
    }

    const float boundedRangeNm = std::min(navigation.steerpointRangeNm, kMaximumDisplayedRangeNm);
    char buffer[24] {};
    std::snprintf(
        buffer,
        sizeof(buffer),
        "%03d>%02d",
        static_cast<int>(std::lround(boundedRangeNm)),
        navigation.steerpointNumber);
    return buffer;
}

std::string FormatTargetAltitudeCircle(const TargetState& target)
{
    char buffer[16] {};
    std::snprintf(buffer, sizeof(buffer), "%02d", static_cast<int>(std::lround(std::min(target.altitudeFeet, detail::kMaximumDisplayedAltitudeFeet) / 1000.0f)));
    return buffer;
}

mfd::Vec2 ToMfdVec2(const HudVec2 value) noexcept
{
    // Keep the type conversion explicit at the generated-UI boundary.
    return mfd::Vec2 {value.x, value.y};
}

std::vector<mfd::Vec2> ToMfdVec2Vector(const HudFunnelControlPoints& points)
{
    std::vector<mfd::Vec2> result;
    result.reserve(points.size());
    for (const HudVec2 point : points)
    {
        result.push_back(ToMfdVec2(point));
    }

    return result;
}

float HudDistance(const HudVec2 start, const HudVec2 end) noexcept
{
    const float dx = end.x - start.x;
    const float dy = end.y - start.y;
    return std::sqrt(dx * dx + dy * dy);
}

float HudAngleDegrees(const HudVec2 start, const HudVec2 end) noexcept
{
    return std::atan2(end.y - start.y, end.x - start.x) * 57.29577951308232f;
}

void HideAirToAirGunReticles(hud_ui::HUDMockupPage& hud)
{
    hud.eegsFunnel.SetVisible(false);
    hud.eegsFunnel.FunnelLeft().SetVisible(false);
    hud.eegsFunnel.FunnelRight().SetVisible(false);
    hud.eegsMrgs.SetVisible(false);
    hud.eegsFeds.SetVisible(false);
    hud.eegsTdCircle.SetVisible(false);
    hud.eegsOneGPipper.SetVisible(false);
    hud.eegsMaxGPipper.SetVisible(false);
    hud.eegsSolutionCircle.SetVisible(false);
    hud.eegsBatr.SetVisible(false);
    hud.tdCircleLimitX.SetVisible(false);
}

void ResetContextualReticles(hud_ui::HUDMockupPage& hud)
{
    hud.targetDesignator.SetVisible(false);
    hud.missileDiamond.SetVisible(false);
    hud.missileLimitX.SetVisible(false);
    hud.missileCircle.SetVisible(false);
    hud.dynamicLaunchZone.SetVisible(false);
    hud.rangeCue.SetVisible(false);
    hud.breakX.SetVisible(false);
    hud.attackSteeringCue.SetVisible(false);
    hud.missileDiamond.Blink = nullptr;
    hud.breakX.Blink = nullptr;

    HideAirToAirGunReticles(hud);

    hud.ccipLimitX.SetVisible(false);

    hud.strafeReticle.SetVisible(false);
    hud.strafeInRangeCue.SetVisible(false);
    hud.strafeBulletTrack.SetVisible(false);
    hud.ccipPipper.SetVisible(false);
    hud.ccipBombFallLine.SetVisible(false);
    hud.ccipSolutionCue.SetVisible(false);
    hud.ccipPullupAnticipationCue.SetVisible(false);

    hud.landingPitchLine.SetVisible(false);
    hud.ilsLocalizerBar.SetVisible(false);
    hud.ilsGlideslopeBar.SetVisible(false);
    hud.ilsCommandSteeringCue.SetVisible(false);
    hud.ilsWSteeringCue.SetVisible(false);
}

void ApplyAttitude(hud_ui::HUDMockupPage& hud, const HudFrame& frame)
{
    const HudAttitudeFrame& attitude = frame.attitude;

    // The pitch ladder is allowed to move beyond the visible horizon clamp so
    // high-attitude motion remains continuous when the true horizon ghosts.
    hud.pitchLadder.SetPosition(ToMfdVec2(attitude.ladderPosition));
    hud.pitchLadder.SetRotationDegrees(attitude.ladderRotationDegrees);

    // The true horizon is hidden when it leaves the HUD glass; a ghost cue is
    // then pinned to the edge to preserve orientation context.
    hud.trueHorizon.SetVisible(attitude.trueHorizonVisible);
    hud.trueHorizon.SetPosition(ToMfdVec2(attitude.trueHorizonPosition));
    hud.trueHorizon.SetRotationDegrees(attitude.trueHorizonRotationDegrees);

    hud.ghostHorizon.SetVisible(attitude.ghostHorizonVisible);
    hud.ghostHorizon.SetPosition(ToMfdVec2(attitude.ghostHorizonPosition));
    hud.ghostHorizon.SetRotationDegrees(attitude.ghostHorizonRotationDegrees);

    hud.flightPathMarker.SetPosition(ToMfdVec2(attitude.fpmPosition));
    hud.fpmLimitX.SetVisible(attitude.fpmLimited);
    hud.fpmLimitX.SetPosition(ToMfdVec2(attitude.fpmPosition));

    // The scale is fixed to the aircraft; the pointer hangs toward the earth.
    hud.bankAngleIndicator.SetPosition(ToMfdVec2(attitude.bankAngleIndicatorPosition));
    hud.bankPointer.SetPosition(ToMfdVec2(attitude.bankAngleIndicatorPosition));
    hud.bankPointer.SetRotationDegrees(attitude.bankAngleIndicatorRotationDegrees);

    hud.zenithCue.SetVisible(attitude.zenithVisible);
    hud.zenithCue.SetPosition(ToMfdVec2(attitude.zenithPosition));
    hud.zenithCue.SetRotationDegrees(attitude.ladderRotationDegrees);

    hud.nadirCue.SetVisible(attitude.nadirVisible);
    hud.nadirCue.SetPosition(ToMfdVec2(attitude.nadirPosition));
    hud.nadirCue.SetRotationDegrees(attitude.ladderRotationDegrees);

    hud.levelRecoveryCue.SetVisible(attitude.levelRecoveryVisible);
    hud.levelRecoveryCue.SetPosition(mfd::Vec2 {0.0f, attitude.inverted ? 0.26f : 0.10f});
    hud.levelRecoveryCue.SetRotationDegrees(attitude.inverted ? attitude.ladderRotationDegrees : 0.0f);
    if (attitude.levelRecoveryVisible)
    {
        // Blink only while visible; clearing the pointer avoids stale animation
        // state when the cue is hidden on the next frame.
        hud.levelRecoveryCue.Blink = hud.caution;
    }
    else
    {
        hud.levelRecoveryCue.Blink = nullptr;
    }
}

void ApplyScaleMark(mfd::client::LineHandle& tick,
                    mfd::client::TextHandle& label,
                    const HudScaleMark& mark,
                    const mfd::Vec2 tickPosition,
                    const mfd::Vec2 labelPosition,
                    std::string labelText)
{
    tick.SetVisible(mark.visible);
    tick.SetPosition(tickPosition);
    label.SetVisible(mark.labelVisible);
    label.SetPosition(labelPosition);
    label.SetText(std::move(labelText));
}

void ApplySpeedTape(hud_ui::HUDMockupPage& hud, const AircraftState& aircraft, const HudMovingScale& scale)
{
    hud_ui::HUDSpeedTapeReticle& tape = hud.speedTape;
    const std::array<mfd::client::LineHandle*, kHudScaleMarkCount> ticks {
        &tape.SpeedMark0(), &tape.SpeedMark1(), &tape.SpeedMark2(), &tape.SpeedMark3(), &tape.SpeedMark4()};
    const std::array<mfd::client::TextHandle*, kHudScaleMarkCount> labels {
        &tape.SpeedLabel0(), &tape.SpeedLabel1(), &tape.SpeedLabel2(), &tape.SpeedLabel3(), &tape.SpeedLabel4()};
    for (std::size_t index = 0U; index < scale.marks.size(); ++index)
    {
        const HudScaleMark& mark = scale.marks[index];
        ApplyScaleMark(
            *ticks[index],
            *labels[index],
            mark,
            mfd::Vec2 {0.0f, mark.offset},
            mfd::Vec2 {-detail::kVerticalScaleLabelX, mark.offset},
            FormatTensLabel(mark.value));
    }

    hud.speedTicks.SetPosition(mfd::Vec2 {0.0f, scale.tickOffset});
    tape.SpeedValue().SetText(FormatInteger(aircraft.calibratedAirspeedKts));
    tape.SpeedKind().SetText("C");
}

void ApplyAltitudeTape(hud_ui::HUDMockupPage& hud, const AircraftState& aircraft, const HudMovingScale& scale)
{
    hud_ui::HUDAltitudeTapeReticle& tape = hud.altitudeTape;
    const std::array<mfd::client::LineHandle*, kHudScaleMarkCount> ticks {
        &tape.AltMark0(), &tape.AltMark1(), &tape.AltMark2(), &tape.AltMark3(), &tape.AltMark4()};
    const std::array<mfd::client::TextHandle*, kHudScaleMarkCount> labels {
        &tape.AltLabel0(), &tape.AltLabel1(), &tape.AltLabel2(), &tape.AltLabel3(), &tape.AltLabel4()};
    for (std::size_t index = 0U; index < scale.marks.size(); ++index)
    {
        const HudScaleMark& mark = scale.marks[index];
        ApplyScaleMark(
            *ticks[index],
            *labels[index],
            mark,
            mfd::Vec2 {0.0f, mark.offset},
            mfd::Vec2 {detail::kVerticalScaleLabelX, mark.offset},
            FormatAltitudeLabel(mark.value));
    }

    hud.altitudeTicks.SetPosition(mfd::Vec2 {0.0f, scale.tickOffset});
    tape.AltValue().SetText(FormatAltitudeFeet(aircraft.altitudeFeet));
    // The scale always shows barometric altitude; radar altitude has its own line.
    tape.AltMode().SetText("B");
}

void ApplyHeadingTape(hud_ui::HUDMockupPage& hud, const AircraftState& aircraft, const HudMovingScale& scale)
{
    hud_ui::HUDHeadingTapeReticle& tape = hud.headingTape;
    const std::array<mfd::client::LineHandle*, kHudScaleMarkCount> ticks {
        &tape.HeadingMark0(), &tape.HeadingMark1(), &tape.HeadingMark2(), &tape.HeadingMark3(), &tape.HeadingMark4()};
    const std::array<mfd::client::TextHandle*, kHudScaleMarkCount> labels {
        &tape.HeadingLabel0(),
        &tape.HeadingLabel1(),
        &tape.HeadingLabel2(),
        &tape.HeadingLabel3(),
        &tape.HeadingLabel4()};
    for (std::size_t index = 0U; index < scale.marks.size(); ++index)
    {
        const HudScaleMark& mark = scale.marks[index];
        ApplyScaleMark(
            *ticks[index],
            *labels[index],
            mark,
            mfd::Vec2 {mark.offset, 0.0f},
            mfd::Vec2 {mark.offset, detail::kHeadingScaleLabelY},
            FormatTensLabel(mark.value));
    }

    tape.HeadingValue().SetText(FormatHeading(aircraft.headingDegrees));
}

void ApplyStatusBlocks(hud_ui::HUDMockupPage& hud,
                       const HudInputSample& input,
                       const HudFrame& frame,
                       const AircraftState& aircraft)
{
    const TargetState target = BuildTargetStateForHud(input.target);
    hud.leftStatus.GValue().SetText("G " + FormatFixedDecimal(aircraft.normalLoadG, 1));
    hud.leftStatus.ArmValue().SetText(ArmStateCaption(input.weapon));
    hud.leftStatus.MachValue().SetText("M " + FormatFixedDecimal(aircraft.mach, 2));
    hud.leftStatus.ModeValue().SetText(ModeCaption(input, frame));
    hud.leftStatus.WeaponValue().SetText(FormatWeaponInventoryText(input.weapon));

    hud.rightStatus.RadarAltitudeValue().SetText(FormatRadarAltitude(aircraft, frame.airData.radarAltitudeVisible));
    hud.rightStatus.RangeValue().SetText(FormatRangeText(target, input, frame));
    hud.rightStatus.TimeValue().SetText(FormatTimingText(frame, input));
    hud.rightStatus.SteerpointValue().SetText(FormatSteerpointText(frame.navigation));

    hud.targetAltitude.SetVisible(input.weapon.masterMode == HudMasterMode::AirToAir && target.valid);
    hud.targetAltitude.TargetAltitudeText().SetText(FormatTargetAltitudeCircle(target));
}

void ApplyAirData(hud_ui::HUDMockupPage& hud,
                  const HudInputSample& input,
                  const HudFrame& frame)
{
    const AircraftState aircraft = BuildAircraftStateForHud(input.aircraft);
    const HudAirDataFrame& airData = frame.airData;
    ApplySpeedTape(hud, aircraft, airData.speedScale);
    ApplyAltitudeTape(hud, aircraft, airData.altitudeScale);
    ApplyHeadingTape(hud, aircraft, airData.headingScale);
    ApplyStatusBlocks(hud, input, frame, aircraft);

    hud.verticalVelocity.VviCaret().SetPosition(mfd::Vec2 {0.0f, airData.verticalVelocityCueY});
    hud.verticalVelocity.VviValue().SetText(FormatSignedDecimal("", aircraft.verticalSpeedFpm / 1000.0f, 0));

    hud.energyChevronUp.SetVisible(airData.energyChevronUpVisible);
    hud.energyChevronUp.SetPosition(ToMfdVec2(airData.energyChevronUpPosition));
    hud.energyChevronDown.SetVisible(airData.energyChevronDownVisible);
    hud.energyChevronDown.SetPosition(ToMfdVec2(airData.energyChevronDownPosition));
}

void ApplyNavigation(hud_ui::HUDMockupPage& hud, const HudNavigationFrame& navigation)
{
    hud.steerpointCue.SetVisible(navigation.steerpointVisible);
    hud.steerpointCue.SetPosition(ToMfdVec2(navigation.steerpointPosition));
    hud.steerpointLimitX.SetVisible(navigation.steerpointLimited);
    hud.steerpointLimitX.SetPosition(ToMfdVec2(navigation.steerpointPosition));
}

void ApplyAirToAirMissile(hud_ui::HUDMockupPage& hud, const HudFrame& frame)
{
    const HudWeaponFrame& weapon = frame.weapon;
    const bool noEscape = weapon.launchZone.inNoEscapeZone;

    // Weapon symbology is driven entirely by the projected frame. The generated
    // handles do not inspect raw target or panel state.
    hud.targetDesignator.SetVisible(weapon.targetVisible);
    hud.targetDesignator.SetPosition(ToMfdVec2(weapon.targetPosition));
    hud.targetDesignator.SetColor(noEscape ? kHudBright : kHudGreen);

    hud.missileDiamond.SetVisible(weapon.targetVisible);
    hud.missileDiamond.SetPosition(ToMfdVec2(weapon.missileDiamondPosition));
    hud.missileDiamond.SetScale(mfd::Vec2 {weapon.missileDiamondScale, weapon.missileDiamondScale});
    hud.missileDiamond.SetColor(noEscape ? kHudBright : kHudGreen);
    if (noEscape)
    {
        // Blink the diamond only in the no-escape zone; outside that range it
        // should remain a stable target cue.
        hud.missileDiamond.Blink = hud.fast;
    }
    else
    {
        hud.missileDiamond.Blink = nullptr;
    }

    // The geometric limit-X marks a field-of-view-limited diamond. It is a
    // different cue from the too-close Break-X and uses its own reticle.
    hud.missileLimitX.SetVisible(weapon.missileLimitXVisible);
    hud.missileLimitX.SetPosition(ToMfdVec2(weapon.missileLimitXPosition));

    hud.missileCircle.SetVisible(weapon.missileCircleVisible);
    // The missile circle has a fixed place just below the boresight cross.
    hud.missileCircle.SetPosition(ToMfdVec2(detail::MissileCircleHudPosition()));

    hud.dynamicLaunchZone.SetVisible(weapon.dynamicLaunchZoneVisible);
    // Rmax1 is the authored top of the line; the other marks follow their input.
    hud.dynamicLaunchZone.DlzRmax2().SetPosition(mfd::Vec2 {0.0f, weapon.launchZoneRmax2Y});
    hud.dynamicLaunchZone.DlzRmin2().SetPosition(mfd::Vec2 {0.0f, weapon.launchZoneRmin2Y});
    hud.dynamicLaunchZone.DlzRmin1().SetPosition(mfd::Vec2 {0.0f, weapon.launchZoneRmin1Y});
    hud.rangeCue.SetVisible(weapon.rangeCueVisible);
    hud.rangeCue.SetPosition(ToMfdVec2(weapon.rangeCuePosition));

    hud.breakX.SetVisible(weapon.breakXVisible);
    hud.breakX.SetPosition(ToMfdVec2(weapon.targetPosition));
    if (weapon.breakXVisible)
    {
        // The break-X is a caution condition and therefore uses the caution
        // blink channel while the target is too close.
        hud.breakX.Blink = hud.caution;
    }
    else
    {
        hud.breakX.Blink = nullptr;
    }

    hud.attackSteeringCue.SetVisible(weapon.attackSteeringCueVisible);
    hud.attackSteeringCue.SetPosition(ToMfdVec2(weapon.attackSteeringCuePosition));
    hud.attackSteeringCue.SetRotationDegrees(frame.attitude.ladderRotationDegrees);

    if (!weapon.airToAirVisible)
    {
        // Defensive visibility reset: authored A-A primitives may retain their
        // last positions, but they must not remain visible in NAV mode.
        hud.targetDesignator.SetVisible(false);
        hud.missileDiamond.SetVisible(false);
        hud.missileLimitX.SetVisible(false);
        hud.missileCircle.SetVisible(false);
        hud.dynamicLaunchZone.SetVisible(false);
        hud.rangeCue.SetVisible(false);
        hud.breakX.SetVisible(false);
        hud.attackSteeringCue.SetVisible(false);
        hud.missileDiamond.Blink = nullptr;
        hud.breakX.Blink = nullptr;
    }
}

void ApplyAirToAirGun(hud_ui::HUDMockupPage& hud, const HudFrame& frame)
{
    const HudGunFrame& gun = frame.gun;
    hud.eegsFunnel.SetVisible(gun.eegsFunnelVisible);
    if (gun.eegsFunnelVisible)
    {
        hud.eegsFunnel.SetPosition(ToMfdVec2(gun.eegsFunnelPosition));
        hud.eegsFunnel.SetRotationDegrees(gun.eegsFunnelRotationDegrees);
        hud.eegsFunnel.SetScale(mfd::Vec2 {gun.eegsFunnelScaleX, gun.eegsFunnelScaleY});
        hud.eegsFunnel.FunnelLeft().SetVisible(true);
        hud.eegsFunnel.FunnelRight().SetVisible(true);
        hud.eegsFunnel.FunnelLeft().SetControlPoints(ToMfdVec2Vector(gun.eegsFunnelLeftControlPoints));
        hud.eegsFunnel.FunnelRight().SetControlPoints(ToMfdVec2Vector(gun.eegsFunnelRightControlPoints));
    }
    else
    {
        hud.eegsFunnel.FunnelLeft().SetVisible(false);
        hud.eegsFunnel.FunnelRight().SetVisible(false);
    }

    hud.eegsMrgs.SetVisible(gun.mrgsVisible);
    hud.eegsMrgs.SetPosition(ToMfdVec2(gun.mrgsPosition));
    hud.eegsMrgs.SetRotationDegrees(gun.mrgsRotationDegrees);
    hud.eegsMrgs.SetScale(mfd::Vec2 {gun.eegsFunnelScaleX, gun.eegsFunnelScaleY});
    hud.eegsFeds.SetVisible(gun.fedsVisible);

    hud.eegsTdCircle.SetVisible(gun.tdCircleVisible);
    hud.eegsTdCircle.SetPosition(ToMfdVec2(gun.tdCirclePosition));

    // Limit-X overlay when the locked track is clamped to the field-of-view edge.
    hud.tdCircleLimitX.SetVisible(gun.tdCircleLimitXVisible);
    hud.tdCircleLimitX.SetPosition(ToMfdVec2(gun.tdCircleLimitXPosition));

    hud.eegsOneGPipper.SetVisible(gun.oneGPipperVisible);
    hud.eegsOneGPipper.SetPosition(ToMfdVec2(gun.oneGPipperPosition));

    hud.eegsMaxGPipper.SetVisible(gun.maxGPipperVisible);
    hud.eegsMaxGPipper.SetPosition(ToMfdVec2(gun.maxGPipperPosition));

    hud.eegsSolutionCircle.SetVisible(gun.solutionCircleVisible);
    hud.eegsSolutionCircle.SetPosition(ToMfdVec2(gun.solutionCirclePosition));

    hud.eegsBatr.SetVisible(gun.batrVisible);
    hud.eegsBatr.SetPosition(ToMfdVec2(gun.batrPosition));

    if (!gun.airToAirGunVisible)
    {
        // Defensive mode-exit pass: switching straight from EEGS to A-A missile
        // must publish explicit hide commands for the funnel reticle and its
        // Bezier rail primitives.
        HideAirToAirGunReticles(hud);
    }
}

void ApplyAirToGroundCcip(hud_ui::HUDMockupPage& hud, const HudFrame& frame)
{
    const HudAirGroundFrame& airGround = frame.airGround;
    hud.ccipPipper.SetVisible(airGround.ccipVisible);
    hud.ccipPipper.SetPosition(ToMfdVec2(airGround.ccipPipperPosition));

    // When the CCIP pipper reaches the field-of-view edge it stays visible and a
    // limit-X is overlaid on the cue, matching BMS behavior.
    hud.ccipLimitX.SetVisible(airGround.ccipLimitXVisible);
    hud.ccipLimitX.SetPosition(ToMfdVec2(airGround.ccipLimitXPosition));

    hud.ccipBombFallLine.SetVisible(airGround.ccipVisible);
    // The line hangs from the flight-path marker down to the pipper.
    const HudVec2 fallLineTop {airGround.bombFallLineX, frame.attitude.fpmPosition.y};
    const HudVec2 fallLineBottom {airGround.ccipPipperPosition.x, airGround.ccipPipperPosition.y + kCcipPipperRadiusHudUnits};
    const float fallLineLength = HudDistance(fallLineTop, fallLineBottom);
    const HudVec2 fallLineCenter {
        (fallLineTop.x + fallLineBottom.x) * 0.5f,
        (fallLineTop.y + fallLineBottom.y) * 0.5f};
    hud.ccipBombFallLine.SetPosition(ToMfdVec2(fallLineCenter));
    hud.ccipBombFallLine.SetRotationDegrees(HudAngleDegrees(fallLineTop, fallLineBottom));
    hud.ccipBombFallLine.SetScale(mfd::Vec2 {fallLineLength, 1.0f});

    hud.ccipSolutionCue.SetVisible(airGround.solutionCueVisible);
    hud.ccipSolutionCue.SetPosition(ToMfdVec2(airGround.solutionCuePosition));

    hud.ccipPullupAnticipationCue.SetVisible(airGround.pullupAnticipationCueVisible);
    hud.ccipPullupAnticipationCue.SetPosition(ToMfdVec2(airGround.pullupAnticipationCuePosition));
}

void ApplyAirToGroundStrafe(hud_ui::HUDMockupPage& hud, const HudFrame& frame)
{
    const HudGunFrame& gun = frame.gun;
    hud.strafeReticle.SetVisible(gun.strafeVisible);
    hud.strafeReticle.SetPosition(ToMfdVec2(gun.strafePipperPosition));

    hud.strafeInRangeCue.SetVisible(gun.strafeInRangeCueVisible);
    hud.strafeInRangeCue.SetPosition(ToMfdVec2(gun.strafePipperPosition));

    hud.strafeBulletTrack.SetVisible(gun.strafeVisible);
    const HudVec2 gunBoreCrossPosition = detail::GunBoreCrossHudPosition();
    const HudVec2 lineCenter {
        (gunBoreCrossPosition.x + gun.bulletTrackEndPosition.x) * 0.5f,
        (gunBoreCrossPosition.y + gun.bulletTrackEndPosition.y) * 0.5f};
    const float lineLength = HudDistance(gunBoreCrossPosition, gun.bulletTrackEndPosition);
    hud.strafeBulletTrack.SetPosition(ToMfdVec2(lineCenter));
    hud.strafeBulletTrack.SetRotationDegrees(
        HudAngleDegrees(gunBoreCrossPosition, gun.bulletTrackEndPosition));
    hud.strafeBulletTrack.SetScale(mfd::Vec2 {lineLength, 1.0f});
}

void ApplyLandingApproach(hud_ui::HUDMockupPage& hud, const HudInputSample& input, const HudFrame& frame)
{
    const HudApproachFrame& approach = frame.approach;
    hud.landingPitchLine.SetVisible(approach.minusTwoPointFivePitchLineVisible);
    hud.landingPitchLine.SetPosition(ToMfdVec2(approach.minusTwoPointFivePitchLinePosition));
    hud.landingPitchLine.SetRotationDegrees(frame.attitude.ladderRotationDegrees);

    hud.bankAngleIndicator.SetVisible(approach.rollIndicatorVisible);
    hud.bankPointer.SetVisible(approach.rollIndicatorVisible && frame.attitude.bankPointerVisible);
    const float headingTapeY = approach.headingTapeShiftedUp ? kUpperHeadingTapeOffsetY : 0.0f;
    hud.headingTape.SetPosition(mfd::Vec2 {0.0f, headingTapeY});
    hud.headingLadderMask.SetPosition(mfd::Vec2 {0.0f, headingTapeY});
    hud.headingLabelMask.SetPosition(mfd::Vec2 {0.0f, headingTapeY});
    hud.headingTicks.SetPosition(mfd::Vec2 {frame.airData.headingScale.tickOffset, headingTapeY});
    const bool flightPathMarkerVisible = input.approach.flightPathMarkerAvailable &&
        detail::ResolveAircraftVelocityDirection(input.aircraft).valid;
    hud.flightPathMarker.SetVisible(flightPathMarkerVisible);
    if (!flightPathMarkerVisible)
    {
        hud.fpmLimitX.SetVisible(false);
    }

    if (approach.declutterActive)
    {
        hud.attackSteeringCue.SetVisible(false);
    }
}

void ApplyIls(hud_ui::HUDMockupPage& hud, const HudFrame& frame)
{
    const HudIlsFrame& ils = frame.ils;
    hud.ilsLocalizerBar.SetVisible(ils.barsVisible);
    hud.ilsLocalizerBar.SetPosition(ToMfdVec2(ils.localizerBarPosition));

    hud.ilsGlideslopeBar.SetVisible(ils.barsVisible);
    hud.ilsGlideslopeBar.SetPosition(ToMfdVec2(ils.glideslopeBarPosition));

    hud.ilsCommandSteeringCue.SetVisible(ils.commandSteeringVisible);
    hud.ilsCommandSteeringCue.SetPosition(ToMfdVec2(ils.commandSteeringPosition));

    hud.ilsWSteeringCue.SetVisible(ils.wSteeringVisible);
    hud.ilsWSteeringCue.SetPosition(ToMfdVec2(ils.wSteeringPosition));
}

void ApplyWeapon(hud_ui::HUDMockupPage& hud, const HudFrame& frame)
{
    ApplyAirToAirMissile(hud, frame);
    ApplyAirToAirGun(hud, frame);
    ApplyAirToGroundCcip(hud, frame);
    ApplyAirToGroundStrafe(hud, frame);
}
} // namespace

void HudController::Populate(hud_ui::HudUi& ui, const HudInputSample& input) const
{
    // HUD input contract:
    // - Put aircraft physics in `input.aircraft` using SI units:
    //   altitudeMeters, radioAltitudeMeters, yawRad, pitchRad, rollRad,
    //   headingRad, northSpeedMps, eastSpeedMps, downSpeedMps, mach,
    //   normalLoadFactor and specificEnergyRateMps.
    // - Put A-A target data in `input.target`: rangeMeters, closingSpeedMps,
    //   aspectRad, azimuthRad, elevationRad and altitudeMeters.
    // - Put resolved avionics state in `input.weapon`: masterMode, the generic
    //   selected-weapon label/mnemonic/quantity, the already-computed launch
    //   zone and time of flight, and in-flight missile timing.
    // - Put the selected steerpoint in `input.navigation`; an invalid steerpoint
    //   leaves its symbols blank.
    //
    // This function is the only place where semantic aircraft data is converted
    // to generated HUD commands. Raw UI/panel commands must not be wired to
    // HUD output handles directly.
    const HudFrame frame = hud::BuildHudFrame(input);

    hud_ui::HUDMockupPage& hud = ui.HUD();
    ApplyAttitude(hud, frame);
    ApplyAirData(hud, input, frame);
    ApplyNavigation(hud, frame.navigation);
    ResetContextualReticles(hud);
    ApplyWeapon(hud, frame);
    ApplyLandingApproach(hud, input, frame);
    ApplyIls(hud, frame);
}

} // namespace hud
