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

constexpr float kMetersToFeet = 3.280839895013123f;
constexpr float kMetersToNauticalMiles = 1.0f / 1852.0f;
constexpr float kFeetPerNauticalMile = 6076.115f;
// Bound of every printed quantity: wide enough for any aircraft, far below the
// range of `int`, so that a wild external value can never overflow a conversion.
constexpr float kMaximumPrintedValue = 999999.0f;

// Horizontal anchors of the authored scale marks.
constexpr float kScaleTickX = 0.0f;
constexpr float kSpeedLabelX = -0.652f;
constexpr float kAltitudeLabelX = 0.652f;
// Heading scale rows, measured from the middle of the glass.
constexpr float kHeadingRowOffset = 0.86f;
// Labels closer to the index than this would run under the digital read-out.
constexpr float kHeadingLabelClearance = 0.095f;
constexpr float kVerticalLabelClearance = 0.066f;
// The mask of the ticks below zero is 0.7 units high.
constexpr float kScaleMaskX = 0.70f;
constexpr float kLowerMaskHalfHeight = 0.35f;
// Horizontal reach of the launch-zone brackets.
constexpr float kLaunchZoneOuterReach = 0.035f;
constexpr float kLaunchZoneInnerReach = 0.018f;
constexpr float kRangeTickOuterRadius = 0.056f;
constexpr float kRangeTickInnerRadius = 0.040f;

int RoundedForPrint(const float value) noexcept
{
    return static_cast<int>(std::lround(std::clamp(value, -kMaximumPrintedValue, kMaximumPrintedValue)));
}

// Formatting helpers keep text-generation policy local to the controller. The
// simulation still owns physics and units; this file only chooses HUD captions.
std::string FormatInteger(const float value)
{
    char buffer[24] {};
    std::snprintf(buffer, sizeof(buffer), "%d", RoundedForPrint(value));
    return buffer;
}

std::string FormatFixedDecimal(const float value, const int precision)
{
    char buffer[32] {};
    std::snprintf(
        buffer,
        sizeof(buffer),
        "%0.*f",
        precision,
        static_cast<double>(std::clamp(value, -kMaximumPrintedValue, kMaximumPrintedValue)));
    return buffer;
}

std::string FormatTwoDigits(const int value)
{
    char buffer[16] {};
    std::snprintf(buffer, sizeof(buffer), "%02d", value);
    return buffer;
}

// Altitude rounded to ten feet, with a comma after the thousands digit.
std::string FormatAltitude(const float altitudeFeet)
{
    const int feet = RoundedForPrint(altitudeFeet / 10.0f) * 10;
    char buffer[24] {};
    if (feet < 1000)
    {
        std::snprintf(buffer, sizeof(buffer), "%d", feet);
    }
    else
    {
        std::snprintf(buffer, sizeof(buffer), "%d,%03d", feet / 1000, feet % 1000);
    }
    return buffer;
}

// Scale label in thousands and hundreds of feet, such as "15,5".
std::string FormatAltitudeMark(const int altitudeFeet)
{
    char buffer[24] {};
    std::snprintf(buffer, sizeof(buffer), "%02d,%d", altitudeFeet / 1000, altitudeFeet % 1000 / 100);
    return buffer;
}

std::string FormatRadarAltitude(const AircraftState& aircraft, const bool visible)
{
    // The read-out is blanked while the radar altitude is unreliable.
    return visible ? "R " + FormatAltitude(aircraft.radarAltitudeFeet) : std::string {};
}

std::string FormatAltitudeLow(const AircraftInputSample& aircraft)
{
    const float settingMeters = std::isfinite(aircraft.altitudeLowSettingMeters)
        ? aircraft.altitudeLowSettingMeters
        : 0.0f;
    return settingMeters > 0.0f ? "AL " + FormatInteger(settingMeters * kMetersToFeet) : std::string {};
}

// Sensor letter then slant range: tenths of nautical miles, or hundreds of feet
// below one nautical mile.
std::string FormatSlantRange(const char sensorLetter, const float rangeNm)
{
    char buffer[24] {};
    if (rangeNm >= 1.0f)
    {
        std::snprintf(buffer, sizeof(buffer), "%c%05.1f", sensorLetter, static_cast<double>(std::min(rangeNm, 999.9f)));
    }
    else
    {
        std::snprintf(
            buffer, sizeof(buffer), "%c %03d", sensorLetter, RoundedForPrint(rangeNm * kFeetPerNauticalMile / 100.0f));
    }
    return buffer;
}

std::string FormatMinutesSeconds(const float seconds)
{
    constexpr int kMaximumSeconds = 999 * 60 + 59;
    const int total = std::min(RoundedForPrint(seconds), kMaximumSeconds);
    char buffer[24] {};
    std::snprintf(buffer, sizeof(buffer), "%03d:%02d", total / 60, total % 60);
    return buffer;
}

const char* MasterArmCaption(const WeaponInputSample& weapon) noexcept
{
    if (weapon.masterArm)
    {
        return "ARM";
    }
    return weapon.simulateMode ? "SIM" : "";
}

std::string FormatWeaponQuantity(const WeaponInputSample& weapon)
{
    // The label and mnemonic are avionics-resolved facts; the HUD does not know
    // which concrete missile type the aircraft carries.
    const std::string& name =
        weapon.selectedWeaponMnemonic.empty() ? weapon.selectedWeaponLabel : weapon.selectedWeaponMnemonic;
    const std::string quantity = std::to_string(std::max(weapon.selectedWeaponQuantity, 0));
    return name.empty() ? "AAM" : quantity + " " + name;
}

std::string FormatModeText(const HudInputSample& input, const HudFrame& frame)
{
    if (frame.approach.landingVisible)
    {
        return frame.ils.barsVisible ? "ILS" : "NAV";
    }
    switch (input.weapon.weaponMode)
    {
    case HudWeaponMode::None:
        break;
    case HudWeaponMode::AirToAirMissile:
        return FormatWeaponQuantity(input.weapon);
    case HudWeaponMode::AirToAirGun:
        return std::to_string(std::max(input.weapon.gunRoundsRemaining, 0)) + " EEGS";
    case HudWeaponMode::AirToGroundCcip:
        return "CCIP";
    case HudWeaponMode::AirToGroundStrafe:
        return "STRF";
    case HudWeaponMode::AirToGroundCcrp:
        return "CCRP";
    }
    switch (input.weapon.masterMode)
    {
    case HudMasterMode::AirToAir:
        return "AAM";
    case HudMasterMode::AirToGround:
        return "A-G";
    case HudMasterMode::Nav:
    case HudMasterMode::Landing:
        break;
    }
    return "NAV";
}

std::string FormatRangeText(const TargetState& target, const HudInputSample& input, const HudFrame& frame)
{
    if (frame.airGround.ccipVisible || frame.airGround.ccrpVisible)
    {
        return FormatSlantRange('F', frame.airGround.slantRangeFeet / kFeetPerNauticalMile);
    }
    if (frame.gun.strafeVisible)
    {
        return FormatSlantRange('F', frame.gun.strafeSlantRangeFeet / kFeetPerNauticalMile);
    }
    if (input.weapon.masterMode == HudMasterMode::AirToAir)
    {
        const bool radarRange = frame.weapon.targetVisible || frame.gun.tdCircleVisible;
        return radarRange ? FormatSlantRange('F', target.rangeNm) : std::string {};
    }
    const float slantRangeMeters = input.navigation.slantRangeMeters;
    if (input.navigation.steerpointValid && std::isfinite(slantRangeMeters) && slantRangeMeters > 0.0f)
    {
        return FormatSlantRange('B', slantRangeMeters * kMetersToNauticalMiles);
    }
    return "";
}

std::string FormatTimingText(const HudFrame& frame, const HudInputSample& input)
{
    if ((frame.airGround.ccipVisible || frame.airGround.ccrpVisible) &&
        frame.airGround.timeToReleaseSeconds > 0.0f)
    {
        return FormatMinutesSeconds(frame.airGround.timeToReleaseSeconds);
    }
    const float timeToGoSeconds = input.navigation.timeToGoSeconds;
    const bool available =
        input.navigation.steerpointValid && std::isfinite(timeToGoSeconds) && timeToGoSeconds > 0.0f;
    return available ? FormatMinutesSeconds(timeToGoSeconds) : std::string {};
}

std::string FormatSteerpoint(const NavigationInputSample& navigation)
{
    constexpr int kMaximumSteerpointNumber = 99;
    const float distanceNm = navigation.distanceMeters * kMetersToNauticalMiles;
    if (!navigation.steerpointValid || navigation.steerpointNumber < 1 ||
        navigation.steerpointNumber > kMaximumSteerpointNumber || !std::isfinite(distanceNm) || distanceNm < 0.0f)
    {
        return "";
    }
    char buffer[24] {};
    std::snprintf(
        buffer,
        sizeof(buffer),
        "%03d>%02d",
        std::min(RoundedForPrint(distanceNm), 999),
        navigation.steerpointNumber);
    return buffer;
}

// Letter of the missile timeline: A until the seeker is active, T until impact.
std::string FormatMissileTime(const HudWeaponFrame& weapon)
{
    const bool untilImpact = weapon.missileInFlight &&
        (weapon.activeMissilePhase == MissileFlightPhase::Active ||
         weapon.activeMissilePhase == MissileFlightPhase::Terminal ||
         weapon.activeMissilePhase == MissileFlightPhase::Impact);
    const float seconds = weapon.missileInFlight
        ? std::max(weapon.activeMissileTimeRemainingSeconds, 0.0f)
        : weapon.selectedMissileTimeOfFlightSeconds;
    const int displayedSeconds = std::min(RoundedForPrint(std::ceil(seconds)), 99);
    return (untilImpact ? "T" : "A") + FormatTwoDigits(displayedSeconds);
}

std::string FormatTargetAltitude(const TargetState& target)
{
    return FormatTwoDigits(std::min(RoundedForPrint(target.altitudeFeet / 1000.0f), 99));
}

mfd::Vec2 ToMfdVec2(const HudVec2 value) noexcept
{
    // Keep the type conversion explicit at the generated-UI boundary.
    return mfd::Vec2 {value.x, value.y};
}

// A cue limited at the edge of the glass is drawn slightly inside it, so that
// neither the cue nor its limit-X is cut in half.
mfd::Vec2 ToGlassPosition(const HudVec2 value) noexcept
{
    constexpr float kEdgeMargin = 0.05f;
    constexpr float kReach = detail::kHudGlassHalfExtent - kEdgeMargin;
    return mfd::Vec2 {
        std::clamp(value.x, -kReach, kReach),
        std::clamp(value.y, detail::kHudGlassCenterY - kReach, detail::kHudGlassCenterY + kReach)};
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

/** Tick and label of one mark of the airspeed or altitude scale. */
struct ScaleMarkHandles
{
    mfd::client::LineHandle& tick;
    mfd::client::TextHandle& label;
};

void ApplyScaleMark(const ScaleMarkHandles handles, const HudScaleMark& mark, const float labelX, std::string label)
{
    handles.tick.SetVisible(mark.visible);
    handles.tick.SetPosition(mfd::Vec2 {kScaleTickX, mark.offset});
    handles.label.SetVisible(mark.visible && std::fabs(mark.offset) >= kVerticalLabelClearance);
    handles.label.SetPosition(mfd::Vec2 {labelX, mark.offset});
    handles.label.SetText(std::move(label));
}

bool IsZeroInsideWindow(const HudMovingScale& scale) noexcept
{
    return scale.zeroOffset > -detail::kVerticalScaleHalfWindow;
}

// Position of the mask that hides the ticks below the value zero.
mfd::Vec2 LowerMaskPosition(const float side, const HudMovingScale& scale) noexcept
{
    constexpr float kZeroTickMargin = 0.006f;
    return mfd::Vec2 {
        side * kScaleMaskX,
        detail::kHudGlassCenterY + std::min(scale.zeroOffset, 0.0f) - kZeroTickMargin - kLowerMaskHalfHeight};
}

void SetSegment(mfd::client::LineHandle& line, const HudVec2 start, const HudVec2 end)
{
    line.SetStart(ToMfdVec2(start));
    line.SetEnd(ToMfdVec2(end));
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

void HideAirToAirMissileReticles(hud_ui::HUDMockupPage& hud)
{
    hud.targetDesignator.SetVisible(false);
    hud.missileDiamond.SetVisible(false);
    hud.missileDiamondTicks.SetVisible(false);
    hud.missileLimitX.SetVisible(false);
    hud.missileCircle.SetVisible(false);
    hud.missileRangeMarks.SetVisible(false);
    hud.missileRangeTick.SetVisible(false);
    hud.targetAspectCaret.SetVisible(false);
    hud.dynamicLaunchZone.SetVisible(false);
    hud.rangeCue.SetVisible(false);
    hud.breakX.SetVisible(false);
    hud.attackSteeringCue.SetVisible(false);
    hud.missileDiamond.Blink = nullptr;
    hud.missileDiamondTicks.Blink = nullptr;
    hud.missileCircle.Blink = nullptr;
    hud.missileRangeMarks.Blink = nullptr;
    hud.missileRangeTick.Blink = nullptr;
    hud.breakX.Blink = nullptr;
}

void ResetContextualReticles(hud_ui::HUDMockupPage& hud)
{
    HideAirToAirMissileReticles(hud);
    HideAirToAirGunReticles(hud);
    hud.targetLocatorLine.SetVisible(false);
    hud.targetLocatorAngle.SetVisible(false);

    hud.ccipLimitX.SetVisible(false);

    hud.strafeReticle.SetVisible(false);
    hud.strafeInRangeCue.SetVisible(false);
    hud.strafeBulletTrack.SetVisible(false);
    hud.ccipPipper.SetVisible(false);
    hud.ccipBombFallLine.SetVisible(false);
    hud.ccipSolutionCue.SetVisible(false);
    hud.ccipPullupAnticipationCue.SetVisible(false);
    hud.ccrpTargetBox.SetVisible(false);
    hud.ccrpSteeringLine.SetVisible(false);
    hud.ccrpSolutionCue.SetVisible(false);

    hud.landingPitchLine.SetVisible(false);
    hud.angleOfAttackBracket.SetVisible(false);
    hud.ilsLocalizerBar.SetVisible(false);
    hud.ilsGlideslopeBar.SetVisible(false);
    hud.ilsCommandSteeringCue.SetVisible(false);
    hud.ilsWSteeringCue.SetVisible(false);
}

void ApplyAttitude(hud_ui::HUDMockupPage& hud, const HudFrame& frame)
{
    const HudAttitudeFrame& attitude = frame.attitude;

    // The authored ladder window cuts the bars that leave the center of the glass.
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

    // The roll marks are fixed to the aircraft; the caret stays below the zenith.
    hud.rollIndicatorCaret.SetRotationDegrees(attitude.rollCaretRotationDegrees);

    hud.zenithCue.SetVisible(attitude.zenithVisible);
    hud.zenithCue.SetPosition(ToMfdVec2(attitude.zenithPosition));
    hud.zenithCue.SetRotationDegrees(attitude.ladderRotationDegrees);

    hud.nadirCue.SetVisible(attitude.nadirVisible);
    hud.nadirCue.SetPosition(ToMfdVec2(attitude.nadirPosition));
    hud.nadirCue.SetRotationDegrees(attitude.ladderRotationDegrees);

    hud.levelRecoveryCue.SetVisible(attitude.levelRecoveryVisible);
    hud.levelRecoveryCue.SetPosition(mfd::Vec2 {0.0f, detail::kHudGlassCenterY + (attitude.inverted ? 0.26f : -0.22f)});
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

void ApplySpeedScale(hud_ui::HUDMockupPage& hud, const HudAirDataFrame& airData)
{
    const HudMovingScale& scale = airData.speedScale;
    hud.speedTicks.SetPosition(mfd::Vec2 {-detail::kVerticalScaleX, detail::kHudGlassCenterY + scale.tickOffset});
    hud.speedLowerMask.SetVisible(IsZeroInsideWindow(scale));
    hud.speedLowerMask.SetPosition(LowerMaskPosition(-1.0f, scale));
    const std::array<ScaleMarkHandles, kHudScaleMarkCount> handles { {
        {hud.speedMarks.Mark0Tick(), hud.speedMarks.Mark0Label()},
        {hud.speedMarks.Mark1Tick(), hud.speedMarks.Mark1Label()},
        {hud.speedMarks.Mark2Tick(), hud.speedMarks.Mark2Label()},
        {hud.speedMarks.Mark3Tick(), hud.speedMarks.Mark3Label()},
        {hud.speedMarks.Mark4Tick(), hud.speedMarks.Mark4Label()}} };
    for (std::size_t index = 0U; index < handles.size(); ++index)
    {
        ApplyScaleMark(handles[index], scale.marks[index], kSpeedLabelX, FormatTwoDigits(scale.marks[index].value));
    }

    hud.speedReadout.SpeedValue().SetText(FormatInteger(airData.displayedSpeedKts));
    // An inertial speed is never presented as an airspeed.
    hud.airDataLabels.SpeedKind().SetText(airData.calibratedAirspeedShown ? "C" : "G");
}

void ApplyAltitudeScale(hud_ui::HUDMockupPage& hud, const AircraftState& aircraft, const HudAirDataFrame& airData)
{
    const HudMovingScale& scale = airData.altitudeScale;
    hud.altitudeTicks.SetPosition(mfd::Vec2 {detail::kVerticalScaleX, detail::kHudGlassCenterY + scale.tickOffset});
    hud.altitudeLowerMask.SetVisible(IsZeroInsideWindow(scale));
    hud.altitudeLowerMask.SetPosition(LowerMaskPosition(1.0f, scale));
    const std::array<ScaleMarkHandles, kHudScaleMarkCount> handles { {
        {hud.altitudeMarks.Mark0Tick(), hud.altitudeMarks.Mark0Label()},
        {hud.altitudeMarks.Mark1Tick(), hud.altitudeMarks.Mark1Label()},
        {hud.altitudeMarks.Mark2Tick(), hud.altitudeMarks.Mark2Label()},
        {hud.altitudeMarks.Mark3Tick(), hud.altitudeMarks.Mark3Label()},
        {hud.altitudeMarks.Mark4Tick(), hud.altitudeMarks.Mark4Label()}} };
    for (std::size_t index = 0U; index < handles.size(); ++index)
    {
        ApplyScaleMark(
            handles[index], scale.marks[index], kAltitudeLabelX, FormatAltitudeMark(scale.marks[index].value));
    }
    hud.altitudeReadout.AltitudeValue().SetText(FormatAltitude(aircraft.altitudeFeet));
}

void ApplyHeadingScale(hud_ui::HUDMockupPage& hud, const AircraftState& aircraft, const HudFrame& frame)
{
    const HudMovingScale& scale = frame.airData.headingScale;
    const float rowY = detail::kHudGlassCenterY +
        (frame.approach.headingTapeShiftedUp ? kHeadingRowOffset : -kHeadingRowOffset);
    hud.headingTicks.SetPosition(mfd::Vec2 {scale.tickOffset, rowY});
    hud.headingMarks.SetPosition(mfd::Vec2 {0.0f, rowY});
    hud.headingReadout.SetPosition(mfd::Vec2 {0.0f, rowY});

    const std::array<mfd::client::TextHandle*, kHudScaleMarkCount> labels {
        &hud.headingMarks.Mark0Label(),
        &hud.headingMarks.Mark1Label(),
        &hud.headingMarks.Mark2Label(),
        &hud.headingMarks.Mark3Label(),
        &hud.headingMarks.Mark4Label()};
    for (std::size_t index = 0U; index < labels.size(); ++index)
    {
        const HudScaleMark& mark = scale.marks[index];
        labels[index]->SetVisible(mark.visible && std::fabs(mark.offset) >= kHeadingLabelClearance);
        labels[index]->SetPosition(mfd::Vec2 {mark.offset, 0.0f});
        labels[index]->SetText(FormatTwoDigits(mark.value));
    }
    hud.headingReadout.HeadingValue().SetText(FormatHeading(aircraft.headingDegrees));
}

void ApplyDataBlocks(hud_ui::HUDMockupPage& hud, const AircraftState& aircraft, const HudInputSample& input, const HudFrame& frame)
{
    hud.airDataLabels.LoadFactorValue().SetText(FormatFixedDecimal(aircraft.normalLoadG, 1));

    const float maximumLoadFactor = input.aircraft.maximumNormalLoadFactor;
    hud.leftStatus.ArmValue().SetText(MasterArmCaption(input.weapon));
    hud.leftStatus.MachValue().SetText(FormatFixedDecimal(aircraft.mach, 2));
    hud.leftStatus.MaxGValue().SetText(
        std::isfinite(maximumLoadFactor) && maximumLoadFactor > 0.0f ? FormatFixedDecimal(maximumLoadFactor, 1)
                                                                     : std::string {});
    hud.leftStatus.ModeValue().SetText(FormatModeText(input, frame));

    const TargetState target = BuildTargetStateForHud(input.target);
    hud.rightStatus.RadarAltitudeValue().SetText(FormatRadarAltitude(aircraft, frame.airData.radarAltitudeVisible));
    hud.rightStatus.AltitudeLowValue().SetText(FormatAltitudeLow(input.aircraft));
    hud.rightStatus.RangeValue().SetText(FormatRangeText(target, input, frame));
    hud.rightStatus.TimeValue().SetText(FormatTimingText(frame, input));
    hud.rightStatus.SteerpointValue().SetText(FormatSteerpoint(input.navigation));
}

void ApplyAirData(hud_ui::HUDMockupPage& hud, const HudInputSample& input, const HudFrame& frame)
{
    const AircraftState aircraft = BuildAircraftStateForHud(input.aircraft);
    ApplySpeedScale(hud, frame.airData);
    ApplyAltitudeScale(hud, aircraft, frame.airData);
    ApplyHeadingScale(hud, aircraft, frame);
    ApplyDataBlocks(hud, aircraft, input, frame);
}

void ApplyTargetLocator(hud_ui::HUDMockupPage& hud, const HudTargetLocator& locator)
{
    hud.targetLocatorLine.SetVisible(true);
    hud.targetLocatorLine.SetRotationDegrees(locator.rotationDegrees);
    hud.targetLocatorAngle.SetVisible(true);
    hud.targetLocatorAngle.SetPosition(ToMfdVec2(locator.anglePosition));
    hud.targetLocatorAngle.LocatorAngleValue().SetText(FormatInteger(locator.angleDegrees));
}

void ApplyLaunchZone(hud_ui::HUDMockupPage& hud, const HudWeaponFrame& weapon)
{
    const HudLaunchZoneScale& scale = weapon.launchZoneScale;
    hud.dynamicLaunchZone.SetVisible(weapon.dynamicLaunchZoneVisible);
    // Outer bracket: launch limits, opening right. Inner bracket: no-escape
    // zone, opening left.
    hud.dynamicLaunchZone.DlzKinematic().SetPoints(
        {mfd::Vec2 {kLaunchZoneOuterReach, scale.rmax1Offset},
         mfd::Vec2 {0.0f, scale.rmax1Offset},
         mfd::Vec2 {0.0f, scale.rmin1Offset},
         mfd::Vec2 {kLaunchZoneOuterReach, scale.rmin1Offset}});
    hud.dynamicLaunchZone.DlzManeuver().SetPoints(
        {mfd::Vec2 {0.0f, scale.rmax2Offset},
         mfd::Vec2 {kLaunchZoneInnerReach, scale.rmax2Offset},
         mfd::Vec2 {kLaunchZoneInnerReach, scale.rmin2Offset},
         mfd::Vec2 {0.0f, scale.rmin2Offset}});
    // The expanded scale has no round top value to print.
    hud.dynamicLaunchZone.DlzScaleValue().SetText(scale.expanded ? std::string {} : FormatInteger(scale.topRangeNm));
    hud.dynamicLaunchZone.DlzTimeValue().SetText(FormatMissileTime(weapon));

    hud.rangeCue.SetVisible(weapon.rangeCueVisible);
    hud.rangeCue.SetPosition(
        mfd::Vec2 {detail::kLaunchZoneX, detail::kHudGlassCenterY + weapon.rangeCuePosition.y});
    hud.rangeCue.ClosureValue().SetText(FormatInteger(weapon.closureKts));
}

void ApplyMissileReticle(hud_ui::HUDMockupPage& hud, const HudWeaponFrame& weapon)
{
    const mfd::Vec2 center = ToMfdVec2(weapon.missileCirclePosition);
    hud.missileCircle.SetVisible(weapon.missileCircleVisible);
    hud.missileCircle.SetPosition(center);
    hud.missileCircle.MissileCircle().SetRadius(weapon.missileCircleRadius);

    // Marks and tick are authored for the default reticle radius.
    const float radiusRatio = weapon.missileCircleRadius / detail::kDefaultMissileReticleRadius;
    hud.missileRangeMarks.SetVisible(weapon.shortRangeCueVisible);
    hud.missileRangeMarks.SetPosition(center);
    hud.missileRangeMarks.SetScale(mfd::Vec2 {radiusRatio, radiusRatio});
    hud.missileRangeTick.SetVisible(weapon.shortRangeCueVisible);
    hud.missileRangeTick.SetPosition(center);
    hud.missileRangeTick.SetScale(mfd::Vec2 {radiusRatio, radiusRatio});
    hud.missileRangeTick.SetRotationDegrees(weapon.shortRangeRotationDegrees);

    hud.targetAspectCaret.SetVisible(weapon.targetAspectVisible);
    hud.targetAspectCaret.SetPosition(ToMfdVec2(weapon.targetAspectPosition));
    hud.targetAspectCaret.SetRotationDegrees(weapon.targetAspectRotationDegrees);
}

void ApplyAirToAirMissile(hud_ui::HUDMockupPage& hud, const TargetInputSample& target, const HudFrame& frame)
{
    const HudWeaponFrame& weapon = frame.weapon;
    const bool noEscape = weapon.launchZone.inNoEscapeZone;

    // Weapon symbology is driven entirely by the projected frame. The generated
    // handles do not inspect raw target or panel state.
    hud.targetDesignator.SetVisible(weapon.targetVisible && !weapon.targetLimited);
    hud.targetDesignator.SetPosition(ToMfdVec2(weapon.targetPosition));
    hud.targetDesignator.TargetAltitudeValue().SetText(FormatTargetAltitude(BuildTargetStateForHud(target)));
    if (weapon.targetLocator.visible)
    {
        ApplyTargetLocator(hud, weapon.targetLocator);
    }

    hud.missileDiamondTicks.SetVisible(weapon.missileDiamondTicksVisible);
    hud.missileDiamondTicks.SetPosition(ToGlassPosition(weapon.missileDiamondPosition));
    hud.missileDiamondTicks.SetScale(mfd::Vec2 {weapon.missileDiamondScale, weapon.missileDiamondScale});

    hud.missileDiamond.SetVisible(weapon.targetVisible);
    hud.missileDiamond.SetPosition(ToGlassPosition(weapon.missileDiamondPosition));
    hud.missileDiamond.SetScale(mfd::Vec2 {weapon.missileDiamondScale, weapon.missileDiamondScale});
    hud.missileDiamond.SetColor(noEscape ? kHudBright : kHudGreen);
    if (noEscape)
    {
        // Diamond and reticle flash together in the no-escape zone only;
        // outside that range they remain stable cues.
        hud.missileDiamond.Blink = hud.fast;
        hud.missileDiamondTicks.Blink = hud.fast;
        hud.missileCircle.Blink = hud.fast;
        hud.missileRangeMarks.Blink = hud.fast;
        hud.missileRangeTick.Blink = hud.fast;
    }
    else
    {
        hud.missileDiamond.Blink = nullptr;
        hud.missileDiamondTicks.Blink = nullptr;
        hud.missileCircle.Blink = nullptr;
        hud.missileRangeMarks.Blink = nullptr;
        hud.missileRangeTick.Blink = nullptr;
    }

    // The geometric limit-X marks a field-of-view-limited diamond. It is a
    // different cue from the too-close Break-X and uses its own reticle.
    hud.missileLimitX.SetVisible(weapon.missileLimitXVisible);
    hud.missileLimitX.SetPosition(ToGlassPosition(weapon.missileLimitXPosition));

    ApplyMissileReticle(hud, weapon);
    ApplyLaunchZone(hud, weapon);

    hud.breakX.SetVisible(weapon.breakXVisible);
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

    if (!weapon.airToAirVisible)
    {
        // Defensive visibility reset: authored A-A primitives may retain their
        // last positions, but they must not remain visible in NAV mode.
        HideAirToAirMissileReticles(hud);
    }
}

void ApplyFeds(hud_ui::HUDMockupPage& hud, const HudGunFrame& gun)
{
    hud.eegsFeds.SetVisible(gun.fedsVisible);
    hud.eegsFeds.SetPosition(ToMfdVec2(gun.eegsFunnelPosition));
    const std::array<mfd::client::CircleHandle*, kHudFedsDotCount> dots {
        &hud.eegsFeds.FedsLeft0(),
        &hud.eegsFeds.FedsRight0(),
        &hud.eegsFeds.FedsLeft1(),
        &hud.eegsFeds.FedsRight1(),
        &hud.eegsFeds.FedsLeft2(),
        &hud.eegsFeds.FedsRight2()};
    for (std::size_t index = 0U; index < dots.size(); ++index)
    {
        dots[index]->SetPosition(ToMfdVec2(gun.fedsPositions[index]));
    }
}

// The arc covers one clock hour per 1000 feet, clockwise from the top. As the
// range decreases, its free end unwinds counter-clockwise.
void ApplyTargetRangeArc(hud_ui::HUDMockupPage& hud, const float arcDegrees)
{
    constexpr float kTopAngleDegrees = 90.0f;
    constexpr float kDegreesToRadians = 0.017453292519943295f;
    const float endAngleDegrees = kTopAngleDegrees - arcDegrees;
    hud.eegsTdCircle.TdRangeArc().SetStartAngleDegrees(endAngleDegrees);
    hud.eegsTdCircle.TdRangeArc().SetEndAngleDegrees(kTopAngleDegrees);
    const float cosine = std::cos(endAngleDegrees * kDegreesToRadians);
    const float sine = std::sin(endAngleDegrees * kDegreesToRadians);
    SetSegment(
        hud.eegsTdCircle.TdRangeTick(),
        HudVec2 {kRangeTickOuterRadius * cosine, kRangeTickOuterRadius * sine},
        HudVec2 {kRangeTickInnerRadius * cosine, kRangeTickInnerRadius * sine});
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
    ApplyFeds(hud, gun);

    hud.eegsTdCircle.SetVisible(gun.tdCircleVisible);
    hud.eegsTdCircle.SetPosition(ToGlassPosition(gun.tdCirclePosition));
    ApplyTargetRangeArc(hud, gun.tdRangeArcDegrees);

    // Limit-X overlay when the locked track is clamped to the field-of-view edge.
    hud.tdCircleLimitX.SetVisible(gun.tdCircleLimitXVisible);
    hud.tdCircleLimitX.SetPosition(ToGlassPosition(gun.tdCircleLimitXPosition));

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
    hud.ccipPipper.SetPosition(ToGlassPosition(airGround.ccipPipperPosition));

    // When the CCIP pipper reaches the field-of-view edge it stays visible and a
    // limit-X is overlaid on the cue, matching BMS behavior.
    hud.ccipLimitX.SetVisible(airGround.ccipLimitXVisible);
    hud.ccipLimitX.SetPosition(ToGlassPosition(airGround.ccipLimitXPosition));

    hud.ccipBombFallLine.SetVisible(airGround.ccipVisible);
    SetSegment(hud.ccipBombFallLine.Segment(), airGround.bombFallLineStart, airGround.bombFallLineEnd);

    hud.ccipSolutionCue.SetVisible(airGround.solutionCueVisible);
    hud.ccipSolutionCue.SetPosition(ToGlassPosition(airGround.solutionCuePosition));

    hud.ccipPullupAnticipationCue.SetVisible(airGround.pullupAnticipationCueVisible);
    hud.ccipPullupAnticipationCue.SetPosition(ToGlassPosition(airGround.pullupAnticipationCuePosition));
}

void ApplyAirToGroundCcrp(hud_ui::HUDMockupPage& hud, const HudAirGroundFrame& airGround)
{
    hud.ccrpTargetBox.SetVisible(airGround.ccrpTargetVisible);
    hud.ccrpTargetBox.SetPosition(ToMfdVec2(airGround.ccrpTargetPosition));
    if (airGround.targetLocator.visible)
    {
        ApplyTargetLocator(hud, airGround.targetLocator);
    }

    hud.ccrpSteeringLine.SetVisible(airGround.ccrpVisible);
    SetSegment(hud.ccrpSteeringLine.Segment(), airGround.steeringLineTop, airGround.steeringLineBottom);

    hud.ccrpSolutionCue.SetVisible(airGround.releaseCueVisible);
    hud.ccrpSolutionCue.SetPosition(ToMfdVec2(airGround.releaseCuePosition));
    hud.ccrpSolutionCue.SetRotationDegrees(airGround.steeringRotationDegrees);
}

void ApplyAirToGroundStrafe(hud_ui::HUDMockupPage& hud, const HudFrame& frame)
{
    const HudGunFrame& gun = frame.gun;
    hud.strafeReticle.SetVisible(gun.strafeVisible);
    hud.strafeReticle.SetPosition(ToGlassPosition(gun.strafePipperPosition));

    hud.strafeInRangeCue.SetVisible(gun.strafeInRangeCueVisible);
    hud.strafeInRangeCue.SetPosition(ToGlassPosition(gun.strafePipperPosition));

    hud.strafeBulletTrack.SetVisible(gun.strafeVisible);
    SetSegment(hud.strafeBulletTrack.Segment(), gun.bulletTrackStartPosition, gun.bulletTrackEndPosition);
}

void ApplyLandingApproach(hud_ui::HUDMockupPage& hud, const HudInputSample& input, const HudFrame& frame)
{
    const HudApproachFrame& approach = frame.approach;
    hud.landingPitchLine.SetVisible(approach.minusTwoPointFivePitchLineVisible);
    hud.landingPitchLine.SetPosition(ToMfdVec2(approach.minusTwoPointFivePitchLinePosition));
    hud.landingPitchLine.SetRotationDegrees(frame.attitude.ladderRotationDegrees);

    hud.angleOfAttackBracket.SetVisible(approach.angleOfAttackBracketVisible);
    hud.angleOfAttackBracket.SetPosition(ToMfdVec2(approach.angleOfAttackBracketPosition));

    hud.rollIndicator.SetVisible(approach.rollIndicatorVisible);
    hud.rollIndicatorCaret.SetVisible(approach.rollIndicatorVisible);
    const bool flightPathMarkerVisible = input.approach.flightPathMarkerAvailable &&
        detail::ResolveAircraftVelocityDirection(input.aircraft).valid;
    hud.flightPathMarker.SetVisible(flightPathMarkerVisible);
    if (input.weapon.weaponReleaseConsent)
    {
        hud.flightPathMarker.Blink = hud.fast;
    }
    else
    {
        hud.flightPathMarker.Blink = nullptr;
    }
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

void ApplyNavigation(hud_ui::HUDMockupPage& hud, const HudNavigationFrame& navigation)
{
    hud.steerpointDiamond.SetVisible(navigation.steerpointVisible);
    hud.steerpointDiamond.SetPosition(ToGlassPosition(navigation.steerpointPosition));
    hud.steerpointLimitX.SetVisible(navigation.steerpointLimited);
    hud.steerpointLimitX.SetPosition(ToGlassPosition(navigation.steerpointPosition));
    hud.greatCircleSteeringCue.SetVisible(navigation.greatCircleCueVisible);
    hud.greatCircleSteeringCue.SetPosition(ToMfdVec2(navigation.greatCircleCuePosition));
    hud.greatCircleSteeringCue.SetRotationDegrees(navigation.greatCircleCueRotationDegrees);
}

void ApplyWeapon(hud_ui::HUDMockupPage& hud, const TargetInputSample& target, const HudFrame& frame)
{
    ApplyAirToAirMissile(hud, target, frame);
    ApplyAirToAirGun(hud, frame);
    ApplyAirToGroundCcip(hud, frame);
    ApplyAirToGroundCcrp(hud, frame.airGround);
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
    //
    // This function is the only place where semantic aircraft data is converted
    // to generated HUD commands. Raw UI/panel commands must not be wired to
    // HUD output handles directly.
    const HudFrame frame = hud::BuildHudFrame(input);

    hud_ui::HUDMockupPage& hud = ui.HUD();
    ApplyAttitude(hud, frame);
    ApplyAirData(hud, input, frame);
    ResetContextualReticles(hud);
    ApplyWeapon(hud, input.target, frame);
    ApplyNavigation(hud, frame.navigation);
    ApplyLandingApproach(hud, input, frame);
    ApplyIls(hud, frame);
}

} // namespace hud
