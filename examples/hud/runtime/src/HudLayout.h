/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief Internal authored-layout constants shared by HUD runtime components.
 */

#include "hud/HudTypes.h"

namespace hud
{
namespace detail
{
/**
 * @brief Returns the authored Gun Bore Cross position in HUD page coordinates.
 * @return High-mounted gun-line reference with a visible upper combiner margin.
 */
constexpr HudVec2 GunBoreCrossHudPosition() noexcept
{
    return HudVec2 {0.0f, 0.82f};
}

/** @brief Returns the authored center of the missile circle. @return Center in HUD page coordinates. */
constexpr HudVec2 MissileCircleHudPosition() noexcept
{
    return HudVec2 {0.0f, 0.42f};
}

/**
 * @brief Returns the center of the fixed bank scale.
 * @param landing True in the landing presentation: the flight-path marker comes
 * down and the heading scale leaves the lower glass, so the bank scale moves there.
 * @return Center in HUD page coordinates.
 */
constexpr HudVec2 BankScaleHudPosition(const bool landing) noexcept
{
    return HudVec2 {0.0f, landing ? -0.50f : -0.08f};
}

/** Authored spacing between two ticks of the speed and altitude combs. */
constexpr float kVerticalScaleTickSpacingHudUnits = 0.045f;
/** Authored spacing between two ticks of the heading comb. */
constexpr float kHeadingScaleTickSpacingHudUnits = 0.1f;
/** Horizontal anchor of the speed-scale labels; the altitude scale mirrors it. */
constexpr float kVerticalScaleLabelX = 0.615f;
/** Highest altitude shown, on the ten-foot grid of the boxed readout. */
constexpr float kMaximumDisplayedAltitudeFeet = 99990.0f;
/** Vertical anchor of the heading-scale labels. */
constexpr float kHeadingScaleLabelY = -0.545f;
} // namespace detail
} // namespace hud
