/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief Runtime-private geometry of the moving HUD scales and of the launch-zone scale.
 */

#include "hud/HudTypes.h"

namespace hud
{
namespace detail
{
/** @brief Airspeed scale: a tick every 10 knots, mark values in tens of knots. */
HudMovingScale BuildSpeedScale(float speedKts) noexcept;

/**
 * @brief Altitude scale, mark values in feet.
 * @param altitudeFeet Displayed altitude.
 * @param fineScale False for 100 foot ticks, true for the 20 foot ticks of the approach.
 */
HudMovingScale BuildAltitudeScale(float altitudeFeet, bool fineScale) noexcept;

/** @brief Heading scale: a tick every 5 degrees, mark values in tens of degrees within `[0, 35]`. */
HudMovingScale BuildHeadingScale(float headingDegrees) noexcept;

/**
 * @brief Places one launch zone and the target range on a linear range scale.
 *
 * Up to 110 percent of the maximum range the scale is expanded and its top is
 * that range. Beyond, its top is the smallest of 10, 20, 40, 80 and 160 nautical
 * miles that holds the target range.
 *
 * @param zone Sanitized launch zone.
 * @param targetRangeNm Finite, non-negative target range.
 * @return Offsets clamped to the scale; never non-finite.
 */
HudLaunchZoneScale BuildLaunchZoneScale(const LaunchZone& zone, float targetRangeNm) noexcept;
} // namespace detail
} // namespace hud
