/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief Implementation of the moving HUD scales and of the launch-zone scale.
 */

#include "HudScales.h"

#include "HudLayout.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace hud
{
namespace detail
{
namespace
{
// Bound of every displayed value. It keeps the integer mark arithmetic far from
// overflow whatever an external producer sends.
constexpr float kMaximumScaleValue = 1.0e6f;
// Rounding margin that keeps a mark sitting exactly on the window edge.
constexpr float kWindowEdgeTolerance = 0.001f;
constexpr float kExpandedScaleRatio = 1.1f;
constexpr float kMinimumScaleTopNm = 0.1f;
constexpr std::array<float, 5> kRadarRangeScalesNm {10.0f, 20.0f, 40.0f, 80.0f, 160.0f};

struct ScaleDefinition
{
    float unitsPerTick = 1.0f;
    int ticksPerMark = 5;
    float tickSpacing = 0.0f;
    float halfWindow = 0.0f;
};

HudMovingScale BuildScale(const float value, const ScaleDefinition& definition) noexcept
{
    HudMovingScale scale;
    const float safeValue = std::isfinite(value)
        ? std::clamp(value, -kMaximumScaleValue, kMaximumScaleValue)
        : 0.0f;
    const float ticks = safeValue / definition.unitsPerTick;
    scale.tickOffset = (std::floor(ticks) - ticks) * definition.tickSpacing;
    scale.zeroOffset = -ticks * definition.tickSpacing;

    const float ticksPerMark = static_cast<float>(definition.ticksPerMark);
    const int nearestMark = static_cast<int>(std::lround(ticks / ticksPerMark));
    const int firstMark = nearestMark - static_cast<int>(kHudScaleMarkCount / 2U);
    for (std::size_t index = 0U; index < scale.marks.size(); ++index)
    {
        const int markNumber = firstMark + static_cast<int>(index);
        HudScaleMark& mark = scale.marks[index];
        mark.offset = (static_cast<float>(markNumber) * ticksPerMark - ticks) * definition.tickSpacing;
        mark.value = markNumber;
        mark.visible = std::fabs(mark.offset) <= definition.halfWindow + kWindowEdgeTolerance;
    }
    return scale;
}

void HideNegativeMarks(HudMovingScale& scale) noexcept
{
    for (HudScaleMark& mark : scale.marks)
    {
        mark.visible = mark.visible && mark.value >= 0;
    }
}

float RangeToOffset(const float rangeNm, const float topRangeNm) noexcept
{
    const float ratio = std::clamp(rangeNm / topRangeNm, 0.0f, 1.0f);
    return (ratio * 2.0f - 1.0f) * kLaunchZoneHalfHeight;
}

float RadarScaleFor(const float rangeNm) noexcept
{
    for (const float scaleNm : kRadarRangeScalesNm)
    {
        if (rangeNm <= scaleNm)
        {
            return scaleNm;
        }
    }
    return kRadarRangeScalesNm.back();
}
} // namespace

HudMovingScale BuildSpeedScale(const float speedKts) noexcept
{
    constexpr float kKnotsPerTick = 10.0f;
    constexpr int kTicksPerMark = 5;
    HudMovingScale scale = BuildScale(
        speedKts,
        ScaleDefinition {kKnotsPerTick, kTicksPerMark, kVerticalScaleTickSpacing, kVerticalScaleHalfWindow});
    for (HudScaleMark& mark : scale.marks)
    {
        mark.value *= kTicksPerMark;
    }
    HideNegativeMarks(scale);
    return scale;
}

HudMovingScale BuildAltitudeScale(const float altitudeFeet, const bool fineScale) noexcept
{
    constexpr int kCoarseFeetPerTick = 100;
    constexpr int kFineFeetPerTick = 20;
    constexpr int kTicksPerMark = 5;
    const int feetPerTick = fineScale ? kFineFeetPerTick : kCoarseFeetPerTick;
    HudMovingScale scale = BuildScale(
        altitudeFeet,
        ScaleDefinition {
            static_cast<float>(feetPerTick), kTicksPerMark, kVerticalScaleTickSpacing, kVerticalScaleHalfWindow});
    for (HudScaleMark& mark : scale.marks)
    {
        mark.value *= kTicksPerMark * feetPerTick;
    }
    HideNegativeMarks(scale);
    return scale;
}

HudMovingScale BuildHeadingScale(const float headingDegrees) noexcept
{
    constexpr float kDegreesPerTick = 5.0f;
    constexpr int kTicksPerMark = 2;
    constexpr int kMarksPerTurn = 36;
    const float heading = std::isfinite(headingDegrees) ? std::fmod(headingDegrees, 360.0f) : 0.0f;
    HudMovingScale scale = BuildScale(
        heading,
        ScaleDefinition {kDegreesPerTick, kTicksPerMark, kHeadingScaleTickSpacing, kHeadingScaleHalfWindow});
    for (HudScaleMark& mark : scale.marks)
    {
        mark.value = ((mark.value % kMarksPerTurn) + kMarksPerTurn) % kMarksPerTurn;
    }
    return scale;
}

HudLaunchZoneScale BuildLaunchZoneScale(const LaunchZone& zone, const float targetRangeNm) noexcept
{
    HudLaunchZoneScale scale;
    const float expandedTopNm = std::max(zone.rmax1Nm * kExpandedScaleRatio, kMinimumScaleTopNm);
    scale.expanded = targetRangeNm <= expandedTopNm;
    scale.topRangeNm = scale.expanded ? expandedTopNm : RadarScaleFor(targetRangeNm);
    scale.rmax1Offset = RangeToOffset(zone.rmax1Nm, scale.topRangeNm);
    scale.rmax2Offset = RangeToOffset(zone.rmax2Nm, scale.topRangeNm);
    scale.rmin2Offset = RangeToOffset(zone.rmin2Nm, scale.topRangeNm);
    scale.rmin1Offset = RangeToOffset(zone.rmin1Nm, scale.topRangeNm);
    scale.targetRangeOffset = RangeToOffset(targetRangeNm, scale.topRangeNm);
    return scale;
}
} // namespace detail
} // namespace hud
