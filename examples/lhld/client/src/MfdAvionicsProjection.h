/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief Stateless projection of the FCR overlay, ground map and HSD tactical data.
 */

#include "MfdTypes.h"

namespace lhld
{
/**
 * @addtogroup lhld_integration
 * @{
 */

/** @brief Projected symbol of one datalink track. */
struct DatalinkTrackView
{
    /** @brief True when the symbol lies inside the displayed area. */
    bool visible = false;
    /** @brief Symbol position in MFD space. */
    MfdVec2 position {};
    /** @brief Counterclockwise rotation of the heading vector in degrees. */
    float headingRotationDegrees = 0.0f;
};

/** @brief Projected threat ring. */
struct ThreatRingView
{
    /** @brief True when the ring center lies on the HSD range scale. */
    bool visible = false;
    /** @brief Ring center in MFD space. */
    MfdVec2 position {};
    /** @brief Ring radius in MFD logical units. */
    float radius = 0.0f;
};

/** @brief Projected launch zone, drawn beside the FCR range scale. */
struct LaunchZoneView
{
    /** @brief True when a zone and a designated track are published. */
    bool visible = false;
    /** @brief Vertical position of the minimum range. */
    float minimumY = 0.0f;
    /** @brief Vertical position of the shortest no-escape range. */
    float maneuverMinimumY = 0.0f;
    /** @brief Vertical position of the longest no-escape range. */
    float maneuverMaximumY = 0.0f;
    /** @brief Vertical position of the maximum range. */
    float maximumY = 0.0f;
    /** @brief Vertical position of the target range. */
    float targetY = 0.0f;
};

/**
 * @brief Projects a datalink track on the FCR B-scope.
 * @param track Datalink track relative to ownship.
 * @param radar Effective radar state.
 * @param ownship Ownship state.
 * @return Hidden view when the track lies outside the displayed range or azimuth.
 */
DatalinkTrackView ProjectDatalinkOnRadar(const DatalinkTrack& track,
                                         const RadarSettings& radar,
                                         const OwnshipState& ownship) noexcept;

/**
 * @brief Projects a datalink track on the heading-up HSD.
 * @param track Datalink track relative to ownship.
 * @param nav HSD range and presentation.
 * @param ownship Ownship state.
 * @return Hidden view when the track lies beyond the range scale.
 */
DatalinkTrackView ProjectDatalinkOnHsd(const DatalinkTrack& track,
                                       const NavState& nav,
                                       const OwnshipState& ownship) noexcept;

/**
 * @brief Projects one threat ring on the heading-up HSD.
 * @param threat Threat relative to ownship.
 * @param nav HSD range and presentation.
 * @param ownship Ownship state.
 * @return Projected ring; the lethal radius uses the HSD range scale.
 */
ThreatRingView ProjectThreatRing(const ThreatRing& threat,
                                 const NavState& nav,
                                 const OwnshipState& ownship) noexcept;

/**
 * @brief Projects the launch zone against the designated track.
 * @param input Complete sample.
 * @param designatedTrack Designated FCR track slot, or -1.
 */
LaunchZoneView ProjectLaunchZone(const MfdInputSample& input, int designatedTrack) noexcept;

/**
 * @brief Projects one ground-map point on the sector display.
 * @param rangeNm Range from ownship in nautical miles.
 * @param azimuthDeg Azimuth relative to boresight in degrees.
 * @param rangeScaleNm Displayed range scale in nautical miles.
 * @return Hidden symbol when the point lies outside the authored sector.
 */
NavSymbolView ProjectGroundMapPoint(float rangeNm, float azimuthDeg, float rangeScaleNm) noexcept;

/**
 * @brief Returns the ground-map cursor position in MFD space.
 * @param controls Ground-map controls.
 */
MfdVec2 GroundMapCursorPosition(const GroundMapControls& controls) noexcept;

/**
 * @brief Projects the targeting-pod line of sight on its situational cue.
 * @param telemetry Targeting-pod measurements.
 * @return Cue position: ahead is up, straight down is the display center.
 */
MfdVec2 ProjectTgpLineOfSight(const TgpTelemetry& telemetry) noexcept;

/**
 * @brief Projects a weapon seeker line of sight around the boresight cross.
 * @param seekerAngleDeg Horizontal and vertical seeker angles in degrees.
 * @return Position in MFD space, clamped to the authored crosshair extent.
 */
MfdVec2 ProjectSeekerAngle(MfdVec2 seekerAngleDeg) noexcept;

/** @} */
} // namespace lhld
