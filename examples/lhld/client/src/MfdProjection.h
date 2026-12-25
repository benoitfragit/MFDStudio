/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief Stateless projection from semantic MFD state to page symbology geometry.
 */

#include "MfdTypes.h"

namespace lhld
{
/**
 * @addtogroup lhld_integration
 * @{
 */

/**
 * @brief Builds one projected MFD frame from a semantic input sample.
 * @param input Complete semantic MFD state for one frame.
 * @return Projected FCR and HSD geometry consumed by @ref MfdController.
 * @note Stateless. Non-finite inputs are defensively clamped to safe values.
 */
MfdFrame BuildMfdFrame(const MfdInputSample& input) noexcept;

/**
 * @brief Projects one radar track into B-scope MFD coordinates.
 * @param track Sensor-native radar track.
 * @param radar Radar-published effective scan state and range.
 * @param ownship Ownship state used for relative motion and derived altitude.
 * @return Projected track view. The position is defensively clamped to the
 * authored scope, while visibility and lifecycle state are copied from the
 * radar source without applying sensor-domain filtering.
 * @note The input source owns detection-volume, power, designation and
 * track-loss decisions. This function only performs coordinate projection.
 */
RadarTrackView ProjectRadarTrack(const RadarTrack& track,
                                 const RadarSettings& radar,
                                 const OwnshipState& ownship) noexcept;

/**
 * @brief Returns the fixed SMS select-box center for one 1-based station.
 * @param station Station index in [1, kStationCount]; other values return the
 * page center.
 * @return Select-box position in MFD space matching the authored stores diagram.
 */
MfdVec2 StationSelectPosition(int station) noexcept;

/**
 * @brief Converts a point of the FCR page into the normalized cursor input.
 * @param position Position in MFD space, for example under a mouse pointer.
 * @return Cursor position in [-1, 1] that the projection draws at @p position,
 * or at the nearest point of the B-scope.
 */
MfdVec2 RadarCursorFromDisplay(MfdVec2 position) noexcept;

/**
 * @brief Returns the radius of the outer HSD range ring.
 * @param nav HSD presentation.
 * @return Radius in MFD logical units, equal to the HSD range scale.
 */
float HsdOuterRingRadius(const NavState& nav) noexcept;

/**
 * @brief Returns the ownship position on the HSD.
 * @param nav HSD presentation.
 * @return Display center, or a lower position in the depressed presentation.
 */
MfdVec2 HsdOwnshipPosition(const NavState& nav) noexcept;

/**
 * @brief Projects a bearing and range on the heading-up HSD.
 * @param bearingDeg True bearing from ownship in degrees.
 * @param rangeNm Range from ownship in nautical miles.
 * @param nav HSD range and presentation.
 * @param ownship Ownship state.
 * @return Position in MFD space, hidden beyond the range scale.
 */
NavSymbolView ProjectHsdSymbol(float bearingDeg,
                               float rangeNm,
                               const NavState& nav,
                               const OwnshipState& ownship) noexcept;

/** @} */
} // namespace lhld
