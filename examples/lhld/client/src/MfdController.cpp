/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief Implementation of the LHLD generated-UI adapter.
 */

#include "MfdController.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>

#include "LhldUi.h"
#include "MfdAvionicsControls.h"
#include "MfdAvionicsProjection.h"
#include "MfdLegends.h"
#include "MfdPageChrome.h"
#include "MfdProjection.h"
#include "MfdRadarControls.h"
#include "MfdRadarGeometry.h"
#include "mfd/model/Types.h"

namespace lhld
{
namespace
{
constexpr mfd::ColorRgba kRadarSearch {255, 255, 255, 255};
constexpr mfd::ColorRgba kRadarTrackFile {210, 235, 0, 255};
constexpr mfd::ColorRgba kRadarExtrapolated {255, 48, 48, 255};
constexpr mfd::ColorRgba kHsdCurrent {0, 216, 240, 255};
constexpr mfd::ColorRgba kHsdRoute {255, 255, 255, 255};

mfd::Vec2 ToVec(const MfdVec2 value) noexcept
{
    return mfd::Vec2 {value.x, value.y};
}

std::string FormatStationLabel(const StoresState& stores, const int station)
{
    if (!IsStationLoaded(stores, station))
    {
        return "-------\n-------";
    }
    return std::string("1 ") + StationStoreMnemonic(station) + "\n-------";
}

std::string FormatTrackAltitude(const RadarTrackView& view)
{
    return FormatMfdInteger(std::clamp(view.altitudeThousandsFt, -99.0f, 999.0f));
}

constexpr mfd::Vec2 kHiddenTrackPosition {2.0f, 2.0f};

mfd::ColorRgba TrackColor(const RadarTrackView& view, const bool trackFile) noexcept
{
    if (view.extrapolated)
    {
        return kRadarExtrapolated;
    }
    return trackFile ? kRadarTrackFile : kRadarSearch;
}

// Writes the state shared by every FCR track family and returns whether the
// symbol is drawn. A hidden track is parked outside the strobe capture area.
template <typename TrackReticle>
bool ApplyTrackPlacement(TrackReticle& reticle, const RadarTrackView& view, const bool visible)
{
    reticle.SetVisible(visible);
    reticle.SetBlinkEnabled(view.extrapolated);
    reticle.SetPosition(visible ? ToVec(view.position) : kHiddenTrackPosition);
    if (visible)
    {
        reticle.TrackAltitude().SetText(FormatTrackAltitude(view));
    }
    return visible;
}

void ApplyTrackView(lhld_ui::RadarRwsTrackDynamicReticle& reticle, const RadarTrackView& view, const bool visible)
{
    if (!ApplyTrackPlacement(reticle, view, visible))
    {
        return;
    }
    const mfd::ColorRgba color = TrackColor(view, false);
    reticle.SetColor(color);
    reticle.TrackSymbol().SetFillColor(color);
    reticle.TrackSymbol().SetRotationDegrees(view.rotationDegrees);
    reticle.TrackVector().SetRotationDegrees(view.rotationDegrees);
}

void ApplyTrackView(lhld_ui::RadarTwsTrackDynamicReticle& reticle, const RadarTrackView& view, const bool visible)
{
    if (!ApplyTrackPlacement(reticle, view, visible))
    {
        return;
    }
    reticle.SetColor(TrackColor(view, true));
    reticle.TrackSymbol().SetRotationDegrees(view.rotationDegrees);
    reticle.TrackVector().SetRotationDegrees(view.rotationDegrees);
}

void ApplyTrackView(lhld_ui::RadarBuggedTrackDynamicReticle& reticle, const RadarTrackView& view, const bool visible)
{
    if (!ApplyTrackPlacement(reticle, view, visible))
    {
        return;
    }
    const mfd::ColorRgba color = TrackColor(view, true);
    reticle.SetColor(color);
    reticle.TrackSymbol().SetFillColor(color);
    reticle.TrackSymbol().SetRotationDegrees(view.rotationDegrees);
    reticle.TrackVector().SetRotationDegrees(view.rotationDegrees);
}

void ApplyTrackView(lhld_ui::RadarSttTrackDynamicReticle& reticle, const RadarTrackView& view, const bool visible)
{
    if (!ApplyTrackPlacement(reticle, view, visible))
    {
        return;
    }
    reticle.SetColor(TrackColor(view, true));
    reticle.TrackSymbol().SetRotationDegrees(view.rotationDegrees);
    reticle.AspectVector().SetRotationDegrees(view.rotationDegrees);
}

void ApplyTrackView(lhld_ui::RadarAcmTrackDynamicReticle& reticle, const RadarTrackView& view, const bool visible)
{
    if (ApplyTrackPlacement(reticle, view, visible))
    {
        reticle.SetColor(TrackColor(view, true));
    }
}

// The authored steerpoint reticles share one generated contract, so one local
// applicator is clearer than per-reticle copies.
template <typename SteerpointReticle>
void ApplySteerpoint(SteerpointReticle& reticle,
                     const NavSymbolView& view,
                     const int number,
                     const bool current)
{
    reticle.SetVisible(view.visible);
    if (!view.visible)
    {
        return;
    }
    reticle.SetPosition(ToVec(view.position));
    reticle.SetColor(current ? kHsdCurrent : kHsdRoute);
    reticle.StptNum().SetText(FormatMfdInteger(static_cast<float>(number)));
}

void ApplyFlightPlanLeg(lhld_ui::NavFlightLeg1Reticle& reticle,
                        const FlightPlanLegView& view)
{
    reticle.SetVisible(view.visible);
    if (!view.visible)
    {
        return;
    }

    reticle.SetPosition(ToVec(view.position));
    reticle.SetRotationDegrees(view.rotationDegrees);
    reticle.SetScale(mfd::Vec2 {view.length, 1.0f});
    reticle.SetColor(kHsdRoute);
}

void ApplyFlightPlanLeg(lhld_ui::NavFlightLeg2Reticle& reticle,
                        const FlightPlanLegView& view)
{
    reticle.SetVisible(view.visible);
    if (!view.visible)
    {
        return;
    }

    reticle.SetPosition(ToVec(view.position));
    reticle.SetRotationDegrees(view.rotationDegrees);
    reticle.SetScale(mfd::Vec2 {view.length, 1.0f});
    reticle.SetColor(kHsdRoute);
}

void ApplyFlightPlanLeg(lhld_ui::NavFlightLeg3Reticle& reticle,
                        const FlightPlanLegView& view)
{
    reticle.SetVisible(view.visible);
    if (!view.visible)
    {
        return;
    }

    reticle.SetPosition(ToVec(view.position));
    reticle.SetRotationDegrees(view.rotationDegrees);
    reticle.SetScale(mfd::Vec2 {view.length, 1.0f});
    reticle.SetColor(kHsdRoute);
}

void ApplyFlightPlanLeg(lhld_ui::NavFlightLeg4Reticle& reticle,
                        const FlightPlanLegView& view)
{
    reticle.SetVisible(view.visible);
    if (!view.visible)
    {
        return;
    }

    reticle.SetPosition(ToVec(view.position));
    reticle.SetRotationDegrees(view.rotationDegrees);
    reticle.SetScale(mfd::Vec2 {view.length, 1.0f});
    reticle.SetColor(kHsdRoute);
}

void ApplyFlightPlanLeg(lhld_ui::NavFlightLeg5Reticle& reticle,
                        const FlightPlanLegView& view)
{
    reticle.SetVisible(view.visible);
    if (!view.visible)
    {
        return;
    }

    reticle.SetPosition(ToVec(view.position));
    reticle.SetRotationDegrees(view.rotationDegrees);
    reticle.SetScale(mfd::Vec2 {view.length, 1.0f});
    reticle.SetColor(kHsdRoute);
}

void ApplyFlightPlanLeg(lhld_ui::NavFlightLeg6Reticle& reticle,
                        const FlightPlanLegView& view)
{
    reticle.SetVisible(view.visible);
    if (!view.visible)
    {
        return;
    }

    reticle.SetPosition(ToVec(view.position));
    reticle.SetRotationDegrees(view.rotationDegrees);
    reticle.SetScale(mfd::Vec2 {view.length, 1.0f});
    reticle.SetColor(kHsdRoute);
}

void ApplyFlightPlanLeg(lhld_ui::NavFlightLeg7Reticle& reticle,
                        const FlightPlanLegView& view)
{
    reticle.SetVisible(view.visible);
    if (!view.visible)
    {
        return;
    }

    reticle.SetPosition(ToVec(view.position));
    reticle.SetRotationDegrees(view.rotationDegrees);
    reticle.SetScale(mfd::Vec2 {view.length, 1.0f});
    reticle.SetColor(kHsdRoute);
}

// SIM is shown until MASTER ARM allows a live release.
const char* WeaponStatusMnemonic(const StoresState& stores, const bool weaponSelected) noexcept
{
    if (!weaponSelected)
    {
        return "";
    }
    if (stores.masterArm)
    {
        return "RDY";
    }
    return stores.simulateMode ? "SIM" : "SAF";
}

void SetStationLabel(lhld_ui::SmsSmsStationsReticle& reticle, const int station, const std::string& text)
{
    switch (station)
    {
    case 1: reticle.Sta1().SetText(text); break;
    case 2: reticle.Sta2().SetText(text); break;
    case 3: reticle.Sta3().SetText(text); break;
    case 4: reticle.Sta4().SetText(text); break;
    case 5: reticle.Sta5().SetText(text); break;
    case 6: reticle.Sta6().SetText(text); break;
    case 7: reticle.Sta7().SetText(text); break;
    case 8: reticle.Sta8().SetText(text); break;
    case 9: reticle.Sta9().SetText(text); break;
    default: break;
    }
}

void ApplyStationLabels(lhld_ui::SmsSmsStationsReticle& reticle, const StoresState& stores)
{
    for (int station = 1; station <= static_cast<int>(kStationCount); ++station)
    {
        SetStationLabel(reticle, station, FormatStationLabel(stores, station));
    }
}

void ApplyRadar(
    lhld_ui::LhldUi& ui,
    const MfdInputSample& input,
    const RadarFrame& frame,
    std::array<lhld_ui::RadarRwsTrackDynamicReticle*, kMaxRadarTracks>& rwsTracks,
    std::array<lhld_ui::RadarTwsTrackDynamicReticle*, kMaxRadarTracks>& twsTracks,
    std::array<lhld_ui::RadarBuggedTrackDynamicReticle*, kMaxRadarTracks>& buggedTracks,
    std::array<lhld_ui::RadarSttTrackDynamicReticle*, kMaxRadarTracks>& sttTracks,
    std::array<lhld_ui::RadarAcmTrackDynamicReticle*, kMaxRadarTracks>& acmTracks)
{
    auto& radar = ui.Radar();
    const bool acmSelected = input.avionics.controls.acmSelected;

    const bool searchPresentation =
        frame.radarPresentationVisible && !acmSelected && input.radar.submode != RadarSubmode::Stt;
    const bool sttPresentation = frame.buggedVisible &&
        frame.buggedTrack.state == RadarTrackState::SingleTargetTrack;
    radar.strobe = radar.acquisitionStrobe;
    radar.strobe.SetActive(searchPresentation);
    radar.strobe.SetPosition(ToVec(frame.cursorPosition));
    radar.radarAcquisitionCursorVisual.SetVisible(searchPresentation);
    radar.radarAcquisitionCursorVisual.SetPosition(ToVec(frame.cursorPosition));

    radar.radarBscopeFrame.SetVisible(searchPresentation);
    radar.radarAzimuthLimits.SetVisible(frame.azimuthLimitsVisible && !acmSelected);
    radar.radarAzimuthLimits.SetPosition(mfd::Vec2 {frame.azimuthLimitsCenterX, 0.0f});
    radar.radarAzimuthLimits.SetScale(mfd::Vec2 {frame.azimuthLimitsHalfWidth, 1.0f});
    radar.radarHorizon.SetVisible(frame.radarPresentationVisible);
    radar.radarScale.SetVisible(input.radar.operatingState != RadarOperatingState::Off);
    radar.radarOwnship.SetVisible(searchPresentation);
    radar.radarOwnship.SetPosition(mfd::Vec2 {0.0f, -0.52f});
    radar.radarSensorCue.SetVisible(input.radar.operatingState != RadarOperatingState::Off);
    radar.radarTopLabels.Crm().SetText(acmSelected ? "ACM" : "CRM");
    radar.radarTopLabels.Mode().SetText(RadarStatusMnemonic(input));
    const bool expandedDisplay = input.radar.fieldOfView == RadarFieldOfView::Expanded;
    radar.radarFovLabel.Fov().SetText(expandedDisplay ? "EXP" : "NORM");
    radar.radarFovLabel.SetBlink(expandedDisplay, radar.fast);
    radar.radarElevationCaret.SetVisible(searchPresentation);
    radar.radarScanLine.SetVisible(frame.scanLineVisible && !acmSelected);
    radar.radarScanLine.SetPosition(mfd::Vec2 {frame.scanLineX, 0.0f});
    radar.radarExpandReference.SetVisible(frame.expandedReferenceVisible && !acmSelected);
    radar.radarExpandReference.SetPosition(ToVec(frame.expandedReferencePosition));
    radar.radarElevationCaret.SetPosition(mfd::Vec2 {0.0f, frame.elevationCaretY});
    radar.radarCursorData.SetVisible(searchPresentation);
    radar.radarCursorData.SetPosition(ToVec(frame.cursorPosition));
    radar.radarCursorData.MaximumAltitude().SetText(FormatMfdInteger(frame.cursorMaximumAltitudeThousandsFt));
    radar.radarCursorData.MinimumAltitude().SetText(FormatMfdInteger(frame.cursorMinimumAltitudeThousandsFt));
    radar.radarSttInterceptCross.SetVisible(sttPresentation && frame.sttInterceptVisible);
    radar.radarSttInterceptCross.SetPosition(ToVec(frame.sttInterceptPosition));

    radar.DynamicRadarRwsTrack().SetVisible(true);
    radar.DynamicRadarTwsTrack().SetVisible(true);
    radar.DynamicRadarBuggedTrack().SetVisible(true);
    radar.DynamicRadarSttTrack().SetVisible(true);
    radar.DynamicRadarAcmTrack().SetVisible(true);

    // No sensor filtering belongs here: the radar-published state selects one
    // authored symbol family, while active is forwarded by the projection.
    for (std::size_t index = 0; index < kMaxRadarTracks; ++index)
    {
        const RadarTrackView& track = frame.tracks[index];
        const bool rwsVisible = track.visible && track.state == RadarTrackState::Search;
        const bool twsVisible = track.visible && track.state == RadarTrackState::Trackfile;
        const bool systemTarget = track.visible && track.state == RadarTrackState::SystemTarget;
        const bool buggedVisible = systemTarget && !acmSelected;
        const bool acmVisible = systemTarget && acmSelected;
        const bool sttVisible = track.visible && track.state == RadarTrackState::SingleTargetTrack;

        if (rwsVisible && rwsTracks[index] == nullptr)
        {
            rwsTracks[index] = &radar.DynamicRadarRwsTrack().Create();
        }
        if (twsVisible && twsTracks[index] == nullptr)
        {
            twsTracks[index] = &radar.DynamicRadarTwsTrack().Create();
        }
        if (buggedVisible && buggedTracks[index] == nullptr)
        {
            buggedTracks[index] = &radar.DynamicRadarBuggedTrack().Create();
        }
        if (sttVisible && sttTracks[index] == nullptr)
        {
            sttTracks[index] = &radar.DynamicRadarSttTrack().Create();
        }

        if (acmVisible && acmTracks[index] == nullptr)
        {
            acmTracks[index] = &radar.DynamicRadarAcmTrack().Create();
        }

        if (rwsTracks[index] != nullptr)
        {
            ApplyTrackView(*rwsTracks[index], track, rwsVisible);
        }
        if (twsTracks[index] != nullptr)
        {
            ApplyTrackView(*twsTracks[index], track, twsVisible);
        }
        if (buggedTracks[index] != nullptr)
        {
            ApplyTrackView(*buggedTracks[index], track, buggedVisible);
        }
        if (sttTracks[index] != nullptr)
        {
            ApplyTrackView(*sttTracks[index], track, sttVisible);
        }
        if (acmTracks[index] != nullptr)
        {
            ApplyTrackView(*acmTracks[index], track, acmVisible);
        }
    }

    radar.radarDatablock.SetVisible(frame.radarPresentationVisible);
    const int buggedIndex = frame.designatedTrackIndex;
    if (frame.buggedVisible)
    {
        if (buggedIndex >= 0 && buggedIndex < static_cast<int>(kMaxRadarTracks))
        {
            const RadarTrack& track = input.tracks[static_cast<std::size_t>(buggedIndex)];
            char buffer[24] {};
            std::snprintf(
                buffer,
                sizeof(buffer),
                "%d%c",
                std::abs(static_cast<int>(std::lround(track.aspectDeg / 10.0f))),
                track.aspectDeg < 0.0f ? 'L' : 'R');
            radar.radarDatablock.TgtAspectValue().SetText(buffer);
            std::snprintf(buffer, sizeof(buffer), "%+dK", static_cast<int>(std::lround(track.closureKts)));
            radar.radarDatablock.TgtClosureValue().SetText(buffer);
            radar.radarDatablock.TgtHdgValue().SetText(FormatMfdHeading(track.headingDeg));
            radar.radarDatablock.TgtIdentValue().SetText("WAIT");
            std::snprintf(buffer, sizeof(buffer), "%d", static_cast<int>(std::lround(track.speedKts)));
            radar.radarDatablock.TgtGsValue().SetText(buffer);
        }
    }
    else
    {
        radar.radarDatablock.TgtAspectValue().SetText(
            FormatMfdInteger(static_cast<float>(input.radar.scanBars)) + "B");
        radar.radarDatablock.TgtHdgValue().SetText(FormatMfdInteger(RadarScanHalfAngleDeg(input.radar)));
        radar.radarDatablock.TgtIdentValue().SetText("WAIT");
        radar.radarDatablock.TgtGsValue().SetText(FormatMfdInteger(input.ownship.speedKts));
        radar.radarDatablock.TgtClosureValue().SetText("");
    }

    radar.radarPerimeter.RangeTop().SetText(FormatMfdInteger(input.radar.rangeScaleNm));
    radar.radarScale.Scan().SetText("A");
    radar.radarScale.Azimuth().SetText(RadarAzimuthMnemonic(input.radar.azimuthScanWidthDeg));
    radar.radarScale.BarCount().SetText(FormatMfdInteger(static_cast<float>(input.radar.scanBars)));
    radar.radarScale.Band().SetText("B");
    radar.radarScale.IffMode().SetText(RadarIffMnemonic(input.radar.iffMode));
    {
        char buffer[24] {};
        std::snprintf(buffer, sizeof(buffer), "%02d", static_cast<int>(std::lround(input.nav.bullseyeRangeNm)) % 100);
        radar.radarScale.BullRange().SetText(buffer);
        std::snprintf(buffer, sizeof(buffer), "%03d", static_cast<int>(std::lround(input.nav.bullseyeBearingDeg)) % 360);
        radar.radarScale.BullBearing().SetText(buffer);
    }

    radar.radarMessage.SetVisible(input.radar.operatingState != RadarOperatingState::Operating);
    radar.radarMessage.Message().SetText(
        input.radar.operatingState == RadarOperatingState::Off ? "FCR OFF" : "NO RAD");
}

void ApplySms(lhld_ui::SmsMockupPage& sms, const MfdInputSample& input)
{
    const StoresState& stores = input.stores;
    const StoresView view = EffectiveStoresView(input.masterMode, input.avionics.controls.storesView);
    const bool weaponView = view == StoresView::Weapon;
    const int station = stores.selectedStation;
    const bool loaded = IsStationLoaded(stores, station);

    sms.smsStations.SetVisible(!weaponView);
    ApplyStationLabels(sms.smsStations, stores);
    sms.smsSelectBox.SetVisible(view == StoresView::SelectiveJettison && loaded);
    if (loaded)
    {
        sms.smsSelectBox.SetPosition(ToVec(StationSelectPosition(station)));
    }

    const bool missileSelected = loaded && IsAirAirStoreStation(station);
    sms.smsWeapon.SetVisible(true);
    sms.smsWeapon.Status().SetText(weaponView ? WeaponStatusMnemonic(stores, missileSelected) : "");
    sms.smsWeapon.Station().SetText(
        weaponView && missileSelected ? "STA " + FormatMfdInteger(static_cast<float>(station)) : "");
    sms.smsWeapon.Advisory().SetText(CountLoadedStores(stores) == 0 ? "NO STORES" : "");
    ApplyLegends(sms, MfdPage::Sms, input);
}

void ApplyNav(lhld_ui::LhldUi& ui, const MfdInputSample& input, const NavFrame& frame)
{
    auto& nav = ui.Nav();
    const HsdLayers& layers = input.avionics.controls.hsdLayers;
    const bool centered = input.nav.centeredDisplay;
    const MfdVec2 ownship = HsdOwnshipPosition(input.nav);
    const int waypointCount = std::clamp(input.nav.waypointCount, 1, static_cast<int>(kSteerpointCount));

    nav.navRingsCentered.SetVisible(layers.rings && centered);
    nav.navRingsDepressed.SetVisible(layers.rings && !centered);
    nav.navCompass.SetVisible(layers.rings);
    nav.navCompass.SetPosition(ToVec(ownship));
    const float innerRing = HsdOuterRingRadius(input.nav) / (centered ? 2.0f : 3.0f);
    nav.navCompass.SetScale(mfd::Vec2 {innerRing, innerRing});
    nav.navCompass.SetRotationDegrees(frame.compassRotationDegrees);
    nav.navOwnship.SetPosition(ToVec(ownship));
    nav.navRadarVolume.SetVisible(
        layers.radarVolume && input.radar.operatingState == RadarOperatingState::Operating);
    nav.navRadarVolume.SetPosition(ToVec(ownship));
    const RadarVolumeView volume = ProjectRadarVolume(input.radar, input.nav);
    nav.navRadarVolume.LeftLimit().SetEnd(ToVec(volume.leftEnd));
    nav.navRadarVolume.RightLimit().SetEnd(ToVec(volume.rightEnd));
    nav.navRadarVolume.RangeCap().SetRadius(volume.radius);
    nav.navRadarVolume.RangeCap().SetStartAngleDegrees(volume.startAngleDegrees);
    nav.navRadarVolume.RangeCap().SetEndAngleDegrees(volume.endAngleDegrees);
    nav.navRange.Range().SetText(FormatMfdInteger(input.nav.rangeScaleNm));

    ApplyFlightPlanLeg(nav.flightLeg1, frame.flightPlanLegs[0]);
    ApplyFlightPlanLeg(nav.flightLeg2, frame.flightPlanLegs[1]);
    ApplyFlightPlanLeg(nav.flightLeg3, frame.flightPlanLegs[2]);
    ApplyFlightPlanLeg(nav.flightLeg4, frame.flightPlanLegs[3]);
    ApplyFlightPlanLeg(nav.flightLeg5, frame.flightPlanLegs[4]);
    ApplyFlightPlanLeg(nav.flightLeg6, frame.flightPlanLegs[5]);
    ApplyFlightPlanLeg(nav.flightLeg7, frame.flightPlanLegs[6]);

    ApplySteerpoint(
        nav.stpt1, frame.steerpoints[0], input.nav.steerpoints[0].number, input.nav.currentSteerpoint == 1);
    ApplySteerpoint(
        nav.stpt2, frame.steerpoints[1], input.nav.steerpoints[1].number, input.nav.currentSteerpoint == 2);
    ApplySteerpoint(
        nav.stpt3, frame.steerpoints[2], input.nav.steerpoints[2].number, input.nav.currentSteerpoint == 3);
    ApplySteerpoint(
        nav.stpt4, frame.steerpoints[3], input.nav.steerpoints[3].number, input.nav.currentSteerpoint == 4);
    ApplySteerpoint(
        nav.stpt5, frame.steerpoints[4], input.nav.steerpoints[4].number, input.nav.currentSteerpoint == 5);
    ApplySteerpoint(
        nav.stpt6, frame.steerpoints[5], input.nav.steerpoints[5].number, input.nav.currentSteerpoint == 6);
    ApplySteerpoint(
        nav.stpt7, frame.steerpoints[6], input.nav.steerpoints[6].number, input.nav.currentSteerpoint == 7);
    ApplySteerpoint(
        nav.stpt8, frame.steerpoints[7], input.nav.steerpoints[7].number, input.nav.currentSteerpoint == 8);

    nav.navBullseye.SetVisible(frame.bullseye.visible);
    nav.navBullseye.SetPosition(ToVec(frame.bullseye.position));
    nav.navBullseye.SetColor(kHsdCurrent);

    const int current = std::clamp(input.nav.currentSteerpoint, 1, waypointCount);
    const Steerpoint& active = input.nav.steerpoints[static_cast<std::size_t>(current - 1)];
    nav.navData.Stpt().SetText("STPT " + FormatMfdInteger(static_cast<float>(active.number)));
    nav.navData.BearingRange().SetText(
        FormatMfdHeading(active.bearingDeg) + " " + FormatMfdInteger(active.rangeNm));
    nav.navBullseyeData.Range().SetText(FormatMfdInteger(input.nav.bullseyeRangeNm));
    nav.navBullseyeData.Bearing().SetText(FormatMfdHeading(input.nav.bullseyeBearingDeg));
    ApplyLegends(nav, MfdPage::Nav, input);
    ApplySensorOfInterest(nav, input.avionics.controls.sensorOfInterest);
}

void ApplyAg(lhld_ui::AgMockupPage& ag, const MfdInputSample& input)
{
    const StoresState& stores = input.stores;
    const int station = stores.selectedStation;
    const bool weaponSelected = IsAirGroundStoreStation(station) && IsStationLoaded(stores, station);
    const int currentSteerpoint = std::clamp(input.nav.currentSteerpoint, 1, static_cast<int>(kSteerpointCount));
    const Steerpoint& target = input.nav.steerpoints[static_cast<std::size_t>(currentSteerpoint - 1)];

    ag.agProfile.Status().SetText(
        stores.releaseInProgress ? "REL" : WeaponStatusMnemonic(stores, weaponSelected));
    ag.agProfile.Station().SetText(
        weaponSelected ? "STA " + FormatMfdInteger(static_cast<float>(station)) : "NO WPN");
    ag.agProfile.Delivery().SetText("TT " + FormatMfdInteger(static_cast<float>(stores.releaseSeconds)) + "SEC");
    ag.agProfile.Target().SetText(
        "STPT " + FormatMfdInteger(static_cast<float>(target.number)) + "  " + FormatMfdHeading(target.bearingDeg) +
        "/" + FormatMfdInteger(target.rangeNm));
    ag.agProfile.Timer().SetText(
        stores.releaseInProgress ? "IMPACT " + FormatMfdFixed(stores.impactTimeRemainingSeconds, 1) : "");
    ApplyLegends(ag, MfdPage::Ag, input);
}
} // namespace

void MfdController::Initialize(lhld_ui::LhldUi& ui)
{
    auto& radar = ui.Radar();
    rwsTracks_.fill(nullptr);
    twsTracks_.fill(nullptr);
    buggedTracks_.fill(nullptr);
    sttTracks_.fill(nullptr);
    acmTracks_.fill(nullptr);
    fcrOverlay_.Reset();
    sensorPages_.Reset();

    radar.DynamicRadarRwsTrack().SetStrobeMagnetEnabled(false);
    radar.DynamicRadarTwsTrack().SetStrobeMagnetEnabled(false);
    radar.DynamicRadarBuggedTrack().SetStrobeMagnetEnabled(false);
    radar.DynamicRadarSttTrack().SetStrobeMagnetEnabled(false);
    radar.DynamicRadarAcmTrack().SetStrobeMagnetEnabled(false);
    radar.DynamicRadarRwsTrack().SetVisible(false);
    radar.DynamicRadarTwsTrack().SetVisible(false);
    radar.DynamicRadarBuggedTrack().SetVisible(false);
    radar.DynamicRadarSttTrack().SetVisible(false);
    radar.DynamicRadarAcmTrack().SetVisible(false);
}

int MfdController::CapturedTrackIndex() const noexcept
{
    for (std::size_t index = 0; index < kMaxRadarTracks; ++index)
    {
        const bool rwsCaptured =
            rwsTracks_[index] != nullptr && rwsTracks_[index]->IsStrobeCaptured();
        const bool twsCaptured =
            twsTracks_[index] != nullptr && twsTracks_[index]->IsStrobeCaptured();
        if (rwsCaptured || twsCaptured)
        {
            return static_cast<int>(index);
        }
    }
    return -1;
}

void MfdController::Populate(lhld_ui::LhldUi& ui, const MfdInputSample& input)
{
    const MfdFrame frame = BuildMfdFrame(input);
    ApplyRadar(ui, input, frame.radar, rwsTracks_, twsTracks_, buggedTracks_, sttTracks_, acmTracks_);
    fcrOverlay_.Populate(ui.Radar(), input, frame.radar);
    ApplySms(ui.Sms(), input);
    ApplyNav(ui, input, frame.nav);
    ApplyAg(ui.Ag(), input);
    sensorPages_.Populate(ui, input);
}

std::string MfdController::OsbLegend(const MfdPage page, const int osbOneBased, const MfdInputSample& input)
{
    return BuildOsbLegend(page, osbOneBased, input).text;
}
} // namespace lhld
