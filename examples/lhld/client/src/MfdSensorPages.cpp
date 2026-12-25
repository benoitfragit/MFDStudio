/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief Implementation of the added-page adapter.
 */

#include "MfdSensorPages.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

#include "MfdAvionicsProjection.h"
#include "MfdPageChrome.h"
#include "MfdProjection.h"

namespace lhld
{
namespace
{
constexpr mfd::ColorRgba kWhite {255, 255, 255, 255};
constexpr mfd::ColorRgba kThreat {255, 74, 74, 255};
constexpr int kMaximumTimeSeconds = 99 * 60 + 59;

mfd::Vec2 ToVec(const MfdVec2 value) noexcept
{
    return mfd::Vec2 {value.x, value.y};
}

std::string FormatMinutesSeconds(const float seconds)
{
    const float finite = std::isfinite(seconds) ? seconds : 0.0f;
    const int total = static_cast<int>(std::clamp(finite, 0.0f, static_cast<float>(kMaximumTimeSeconds)));
    char buffer[16] {};
    std::snprintf(buffer, sizeof(buffer), "%02d:%02d", total / 60, total % 60);
    return buffer;
}

const char* TrackModeMnemonic(const TgpTrackMode mode) noexcept
{
    switch (mode)
    {
    case TgpTrackMode::Inertial:
        return "INR";
    case TgpTrackMode::Area:
        return "AREA";
    case TgpTrackMode::Point:
        return "POINT";
    }
    return "INR";
}

void ApplyTargetingPod(lhld_ui::TgpMockupPage& page, const MfdInputSample& input)
{
    const TgpControls& controls = input.avionics.controls.tgp;
    const TgpTelemetry& telemetry = input.avionics.tgp;
    const bool video = controls.mode == TgpMode::AirToGround;

    page.tgpCrosshair.SetVisible(video);
    page.tgpNarrowField.SetVisible(video && controls.fieldOfView == TgpFieldOfView::Wide);
    page.tgpTrackBox.SetVisible(video && controls.trackMode == TgpTrackMode::Point);
    page.tgpLineOfSight.SetVisible(video);
    page.tgpLineOfSight.SetPosition(ToVec(ProjectTgpLineOfSight(telemetry)));
    page.tgpData.SetVisible(video);
    page.tgpData.TrackMode().SetText(TrackModeMnemonic(controls.trackMode));
    page.tgpData.Range().SetText("T " + FormatMfdFixed(telemetry.slantRangeNm, 1));
    page.tgpData.TimeToGo().SetText(FormatMinutesSeconds(telemetry.timeToGoSeconds));
    page.tgpLaser.SetVisible(video && controls.laserArmed);
    page.tgpLaser.SetBlink(telemetry.laserFiring, page.fast);

    ApplyLegends(page, MfdPage::Tgp, input);
    ApplySensorOfInterest(page, input.avionics.controls.sensorOfInterest);
}

void ApplyWeaponVideo(lhld_ui::WpnMockupPage& page, const MfdInputSample& input)
{
    const WeaponVideoControls& controls = input.avionics.controls.weaponVideo;
    const WeaponVideoTelemetry& telemetry = input.avionics.weaponVideo;
    const bool video = controls.powered && telemetry.timedOut;

    page.wpnCrosshair.SetVisible(video);
    page.wpnNarrowField.SetVisible(video && !controls.narrowFieldOfView);
    page.wpnSeekerCross.SetVisible(video);
    page.wpnSeekerCross.SetPosition(ToVec(ProjectSeekerAngle(telemetry.seekerAngleDeg)));
    // A steady cross means that the line of sight allows a launch.
    page.wpnSeekerCross.SetBlink(!telemetry.insideLaunchLimits, page.fast);
    page.wpnMessage.SetVisible(!video);
    page.wpnMessage.Message().SetText(controls.powered ? "NOT TIMED OUT" : "PWR OFF");

    ApplyLegends(page, MfdPage::Wpn, input);
    ApplySensorOfInterest(page, input.avionics.controls.sensorOfInterest);
}
} // namespace

void MfdSensorPages::Reset() noexcept
{
    hsdDatalink_.Reset();
    threats_.fill(nullptr);
    groundReturns_.fill(nullptr);
    groundSteerpoint_ = nullptr;
}

void MfdSensorPages::Populate(lhld_ui::LhldUi& ui, const MfdInputSample& input)
{
    PopulateHsdLayers(ui.Nav(), input);
    PopulateGroundMap(ui.GroundMap(), input);
    ApplyTargetingPod(ui.Tgp(), input);
    ApplyWeaponVideo(ui.Wpn(), input);
    ApplyLegends(ui.NavControl(), MfdPage::NavControl, input);
    ApplyLegends(ui.Menu(), MfdPage::Menu, input);
    ApplyLegends(ui.Test(), MfdPage::Test, input);
    ApplyLegends(ui.Dte(), MfdPage::Dte, input);
    ApplyLegends(ui.Blank(), MfdPage::Blank, input);
}

void MfdSensorPages::PopulateHsdLayers(lhld_ui::NavMockupPage& nav, const MfdInputSample& input)
{
    const HsdLayers& layers = input.avionics.controls.hsdLayers;
    DatalinkViews views {};
    if (layers.datalink)
    {
        for (std::size_t index = 0; index < kMaxDatalinkTracks; ++index)
        {
            views[index] = ProjectDatalinkOnHsd(input.avionics.datalink[index], input.nav, input.ownship);
        }
    }
    hsdDatalink_.Populate(nav, input.avionics.datalink, views);

    for (std::size_t index = 0; index < kMaxThreatRings; ++index)
    {
        const ThreatRing& threat = input.avionics.threats[index];
        const ThreatRingView view = ProjectThreatRing(threat, input.nav, input.ownship);
        const bool visible = layers.threats && view.visible;
        lhld_ui::NavThreatRingDynamicReticle*& reticle = threats_[index];
        if (visible && reticle == nullptr)
        {
            reticle = &nav.DynamicNavThreatRing().Create();
        }
        if (reticle == nullptr)
        {
            continue;
        }
        reticle->SetVisible(visible);
        if (visible)
        {
            reticle->SetPosition(ToVec(view.position));
            reticle->SetColor(kThreat);
            reticle->Ring().SetRadius(view.radius);
            reticle->Label().SetText(FormatMfdInteger(static_cast<float>(threat.label)));
        }
    }
}

void MfdSensorPages::PopulateGroundMap(lhld_ui::GroundMapMockupPage& page, const MfdInputSample& input)
{
    const GroundMapControls& controls = input.avionics.controls.groundMap;
    const bool operating = input.radar.operatingState == RadarOperatingState::Operating;

    page.strobe = page.gmCursorStrobe;
    page.strobe.SetActive(operating);
    page.strobe.SetPosition(ToVec(GroundMapCursorPosition(controls)));
    page.gmRange.Range().SetText(FormatMfdInteger(controls.rangeScaleNm));
    page.gmMessage.SetVisible(!operating);
    page.gmMessage.Message().SetText(
        input.radar.operatingState == RadarOperatingState::Off ? "FCR OFF" : "NO RAD");

    for (std::size_t index = 0; index < kMaxGroundReturns; ++index)
    {
        const GroundReturn& groundReturn = input.avionics.groundReturns[index];
        NavSymbolView view;
        if (operating && groundReturn.active)
        {
            view = ProjectGroundMapPoint(groundReturn.rangeNm, groundReturn.azimuthDeg, controls.rangeScaleNm);
        }
        lhld_ui::GmReturnDynamicReticle*& reticle = groundReturns_[index];
        if (view.visible && reticle == nullptr)
        {
            reticle = &page.DynamicGmReturn().Create();
        }
        if (reticle == nullptr)
        {
            continue;
        }
        reticle->SetVisible(view.visible);
        if (view.visible)
        {
            reticle->SetPosition(ToVec(view.position));
            reticle->SetColor(kWhite);
        }
    }

    const int current = std::clamp(input.nav.currentSteerpoint, 1, static_cast<int>(kSteerpointCount));
    const Steerpoint& steerpoint = input.nav.steerpoints[static_cast<std::size_t>(current - 1)];
    const float azimuthDeg = std::remainder(steerpoint.bearingDeg - input.ownship.headingDeg, 360.0f);
    NavSymbolView steerpointView;
    if (operating)
    {
        steerpointView = ProjectGroundMapPoint(steerpoint.rangeNm, azimuthDeg, controls.rangeScaleNm);
    }
    if (steerpointView.visible && groundSteerpoint_ == nullptr)
    {
        groundSteerpoint_ = &page.DynamicGmSteerpoint().Create();
    }
    if (groundSteerpoint_ != nullptr)
    {
        groundSteerpoint_->SetVisible(steerpointView.visible);
        if (steerpointView.visible)
        {
            groundSteerpoint_->SetPosition(ToVec(steerpointView.position));
            groundSteerpoint_->SetColor(kWhite);
        }
    }

    ApplyLegends(page, MfdPage::GroundMap, input);
    ApplySensorOfInterest(page, input.avionics.controls.sensorOfInterest);
}
} // namespace lhld
