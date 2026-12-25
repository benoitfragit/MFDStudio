/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief Implementation of the overlay, ground-map and tactical projections.
 */

#include "MfdAvionicsProjection.h"

#include <algorithm>
#include <cmath>

#include "MfdProjection.h"
#include "MfdRadarGeometry.h"

namespace lhld
{
namespace
{
constexpr float kDegToRad = 0.01745329252f;
constexpr float kFcrDisplayHalfAngleDeg = 60.0f;

// Sector geometry authored in gm_sector.json.
constexpr float kGroundMapApexY = -0.75f;
constexpr float kGroundMapHeight = 1.46f;
constexpr float kGroundMapHalfWidth = 0.76f;
constexpr float kGroundMapHalfAngleDeg = 60.0f;

// Launch-zone column authored beside the B-scope, which spans [-0.75, 0.75].
constexpr float kRangeColumnBottom = -0.75f;
constexpr float kRangeColumnHeight = 1.5f;

// Half size of the capture area authored for the Acquisition strobe in radar.json.
constexpr float kCaptureHalfWidth = 0.09f;
constexpr float kCaptureHalfHeight = 0.07f;
// Keeps symbols whose outline reaches into the capture area out of it.
constexpr float kCaptureMargin = 0.03f;

constexpr float kLineOfSightCueRadius = 0.5f;
constexpr float kSeekerDisplayHalfAngleDeg = 30.0f;
constexpr float kSeekerDisplayRadius = 0.6f;

float Finite(const float value, const float fallback) noexcept
{
    return std::isfinite(value) ? value : fallback;
}

float WrapDegrees(const float degrees) noexcept
{
    return std::remainder(Finite(degrees, 0.0f), 360.0f);
}

float RangeColumnY(const float rangeNm, const float rangeScaleNm) noexcept
{
    const float scale = std::max(1.0f, Finite(rangeScaleNm, 40.0f));
    const float fraction = std::clamp(Finite(rangeNm, 0.0f) / scale, 0.0f, 1.0f);
    return kRangeColumnBottom + fraction * kRangeColumnHeight;
}

bool IsUnderCursor(const MfdVec2 position, const RadarFrame& frame) noexcept
{
    return std::fabs(position.x - frame.cursorPosition.x) <= kCaptureHalfWidth + kCaptureMargin &&
        std::fabs(position.y - frame.cursorPosition.y) <= kCaptureHalfHeight + kCaptureMargin;
}

float RelativeHeadingRotation(const float headingDeg, const OwnshipState& ownship) noexcept
{
    return WrapDegrees(Finite(ownship.headingDeg, 0.0f) - Finite(headingDeg, 0.0f));
}
} // namespace

DatalinkTrackView ProjectDatalinkOnRadar(const DatalinkTrack& track,
                                         const RadarSettings& radar,
                                         const OwnshipState& ownship) noexcept
{
    DatalinkTrackView view;
    if (!track.active)
    {
        return view;
    }

    RadarTrack sensorTrack;
    sensorTrack.active = true;
    sensorTrack.rangeNm = Finite(track.rangeNm, 0.0f);
    sensorTrack.azimuthDeg = WrapDegrees(Finite(track.bearingDeg, 0.0f) - Finite(ownship.headingDeg, 0.0f));
    const RadarDisplayPoint display = RadarTrackDisplayPoint(sensorTrack, radar);
    if (display.rangeNm < 0.0f || display.rangeNm > std::max(1.0f, Finite(radar.rangeScaleNm, 40.0f)) ||
        std::fabs(display.azimuthDeg) > kFcrDisplayHalfAngleDeg)
    {
        return view;
    }

    view.position = ProjectRadarTrack(sensorTrack, radar, ownship).position;
    view.headingRotationDegrees = RelativeHeadingRotation(track.headingDeg, ownship);
    view.visible = true;
    return view;
}

DatalinkTrackView ProjectDatalinkOnHsd(const DatalinkTrack& track,
                                       const NavState& nav,
                                       const OwnshipState& ownship) noexcept
{
    DatalinkTrackView view;
    if (!track.active)
    {
        return view;
    }
    const NavSymbolView symbol = ProjectHsdSymbol(track.bearingDeg, track.rangeNm, nav, ownship);
    view.visible = symbol.visible;
    view.position = symbol.position;
    view.headingRotationDegrees = RelativeHeadingRotation(track.headingDeg, ownship);
    return view;
}

ThreatRingView ProjectThreatRing(const ThreatRing& threat,
                                 const NavState& nav,
                                 const OwnshipState& ownship) noexcept
{
    ThreatRingView view;
    if (!threat.active)
    {
        return view;
    }
    const float scale = std::max(1.0f, Finite(nav.rangeScaleNm, 80.0f));
    const NavSymbolView symbol = ProjectHsdSymbol(threat.bearingDeg, threat.rangeNm, nav, ownship);
    view.position = symbol.position;
    view.radius = std::clamp(Finite(threat.radiusNm, 0.0f) / scale, 0.0f, 1.0f) * HsdOuterRingRadius(nav);
    view.visible = symbol.visible && view.radius > 0.0f;
    return view;
}

RadarVolumeView ProjectRadarVolume(const RadarSettings& radar, const NavState& nav) noexcept
{
    const float hsdRangeNm = std::max(1.0f, Finite(nav.rangeScaleNm, 80.0f));
    const float fcrRangeNm = std::max(1.0f, Finite(radar.rangeScaleNm, 40.0f));
    const float centerDeg =
        std::clamp(Finite(radar.scanCenterAzimuthDeg, 0.0f), -kFcrDisplayHalfAngleDeg, kFcrDisplayHalfAngleDeg);
    const float halfWidthDeg = RadarScanHalfAngleDeg(radar);
    const float leftDeg = centerDeg - halfWidthDeg;
    const float rightDeg = centerDeg + halfWidthDeg;

    RadarVolumeView view;
    view.radius = std::min(fcrRangeNm / hsdRangeNm, 1.0f) * HsdOuterRingRadius(nav);
    view.leftEnd = MfdVec2 {view.radius * std::sin(leftDeg * kDegToRad), view.radius * std::cos(leftDeg * kDegToRad)};
    view.rightEnd =
        MfdVec2 {view.radius * std::sin(rightDeg * kDegToRad), view.radius * std::cos(rightDeg * kDegToRad)};
    view.startAngleDegrees = 90.0f - rightDeg;
    view.endAngleDegrees = 90.0f - leftDeg;
    return view;
}

bool OverlayYieldsToRadarTrack(const MfdVec2 position, const RadarFrame& frame) noexcept
{
    if (!IsUnderCursor(position, frame))
    {
        return false;
    }
    return std::any_of(
        frame.tracks.begin(),
        frame.tracks.end(),
        [&frame](const RadarTrackView& track)
        {
            const bool capturable =
                track.state == RadarTrackState::Search || track.state == RadarTrackState::Trackfile;
            return track.visible && capturable && IsUnderCursor(track.position, frame);
        });
}

LaunchZoneView ProjectLaunchZone(const MfdInputSample& input, const int designatedTrack) noexcept
{
    LaunchZoneView view;
    const LaunchZone& zone = input.avionics.launchZone;
    if (!zone.valid || designatedTrack < 0 || designatedTrack >= static_cast<int>(kMaxRadarTracks))
    {
        return view;
    }

    const float scale = input.radar.rangeScaleNm;
    view.minimumY = RangeColumnY(zone.minimumNm, scale);
    view.maximumY = std::max(view.minimumY, RangeColumnY(zone.maximumNm, scale));
    view.maneuverMinimumY = std::clamp(RangeColumnY(zone.maneuverMinimumNm, scale), view.minimumY, view.maximumY);
    view.maneuverMaximumY =
        std::clamp(RangeColumnY(zone.maneuverMaximumNm, scale), view.maneuverMinimumY, view.maximumY);
    view.targetY = RangeColumnY(input.tracks[static_cast<std::size_t>(designatedTrack)].rangeNm, scale);
    view.visible = true;
    return view;
}

NavSymbolView ProjectGroundMapPoint(const float rangeNm, const float azimuthDeg, const float rangeScaleNm) noexcept
{
    NavSymbolView view;
    if (!std::isfinite(rangeNm) || !std::isfinite(azimuthDeg))
    {
        return view;
    }
    const float fraction = rangeNm / std::max(1.0f, Finite(rangeScaleNm, 40.0f));
    if (fraction < 0.0f || fraction > 1.0f || std::fabs(azimuthDeg) > kGroundMapHalfAngleDeg)
    {
        return view;
    }

    const float radius = fraction * kGroundMapHeight;
    const float angle = azimuthDeg * kDegToRad;
    view.position = MfdVec2 {radius * std::sin(angle), kGroundMapApexY + radius * std::cos(angle)};
    view.visible = std::fabs(view.position.x) <= kGroundMapHalfWidth;
    return view;
}

MfdVec2 GroundMapCursorPosition(const GroundMapControls& controls) noexcept
{
    const float x = std::clamp(Finite(controls.cursorPosition.x, 0.0f), -1.0f, 1.0f);
    const float y = std::clamp(Finite(controls.cursorPosition.y, 0.0f), -1.0f, 1.0f);
    return MfdVec2 {x * kGroundMapHalfWidth, kGroundMapApexY + (y + 1.0f) * 0.5f * kGroundMapHeight};
}

MfdVec2 ProjectTgpLineOfSight(const TgpTelemetry& telemetry) noexcept
{
    const float depression = std::clamp(Finite(telemetry.depressionDeg, 0.0f), 0.0f, 90.0f);
    const float radius = (1.0f - depression / 90.0f) * kLineOfSightCueRadius;
    const float azimuth = WrapDegrees(telemetry.azimuthDeg) * kDegToRad;
    return MfdVec2 {radius * std::sin(azimuth), radius * std::cos(azimuth)};
}

MfdVec2 ProjectSeekerAngle(const MfdVec2 seekerAngleDeg) noexcept
{
    const float x = Finite(seekerAngleDeg.x, 0.0f) / kSeekerDisplayHalfAngleDeg;
    const float y = Finite(seekerAngleDeg.y, 0.0f) / kSeekerDisplayHalfAngleDeg;
    return MfdVec2 {
        std::clamp(x, -1.0f, 1.0f) * kSeekerDisplayRadius,
        std::clamp(y, -1.0f, 1.0f) * kSeekerDisplayRadius};
}
} // namespace lhld
