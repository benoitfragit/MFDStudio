/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief Runtime-private anchors and dimensions of the authored HUD symbology.
 *
 * These values mirror `assets/pages/hud.json` and its reticles. The page origin
 * is the aircraft boresight. The page view is centered half a unit lower, so the
 * glass spans `[-1, 1]` horizontally and `[-1.5, 0.5]` vertically: 7.5 degrees
 * above the boresight and 22.5 degrees below it.
 */

#include "hud/HudTypes.h"

namespace hud
{
namespace detail
{
/** Vertical page coordinate of the middle of the glass. */
constexpr float kHudGlassCenterY = -0.5f;
/** Half extent of the glass in both directions. */
constexpr float kHudGlassHalfExtent = 1.0f;

/**
 * @brief HUD units per milliradian of every fixed-size symbol.
 *
 * Symbols are drawn about 1.5 times larger than the angular scale of the pitch
 * ladder, to stay readable on a 30 degree glass. Offsets between fixed-size
 * symbols use the same scale. Never measure an angle with this constant.
 */
constexpr float kHudSymbolUnitsPerMil = 0.0056f;

/** Flight-path-marker circle radius. */
constexpr float kFpmRadius = 5.0f * kHudSymbolUnitsPerMil;
/** CCIP pipper circle radius. */
constexpr float kCcipPipperRadius = 6.0f * kHudSymbolUnitsPerMil;

/** Radius of the authored missile reticle marks, for a 32.5 mR reticle. */
constexpr float kDefaultMissileReticleRadius = 32.5f * kHudSymbolUnitsPerMil;

/** Distance of the airspeed and altitude scales from the middle of the glass. */
constexpr float kVerticalScaleX = 0.60f;
/** Horizontal position of the launch-zone range scale. */
constexpr float kLaunchZoneX = 0.48f;
/** Spacing of the airspeed and altitude ticks. */
constexpr float kVerticalScaleTickSpacing = 0.032f;
/** Half height of the airspeed and altitude scale windows. */
constexpr float kVerticalScaleHalfWindow = 0.32f;
/** Spacing of the heading ticks. */
constexpr float kHeadingScaleTickSpacing = 0.055f;
/** Half width of the heading scale window. */
constexpr float kHeadingScaleHalfWindow = 0.19f;
/** Half height of the launch-zone range scale. */
constexpr float kLaunchZoneHalfHeight = 0.22f;

/**
 * @brief Returns the authored Gun Bore Cross position in HUD page coordinates.
 * @return The boresight, origin of every conformal symbol and of the EEGS funnel.
 */
constexpr HudVec2 GunBoreCrossHudPosition() noexcept
{
    return HudVec2 {0.0f, 0.0f};
}
} // namespace detail
} // namespace hud
