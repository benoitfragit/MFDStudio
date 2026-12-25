/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief Stateless HUD projection and EEGS funnel implementation.
 */

#include "hud/HudProjection.h"

#include "HudLayout.h"
#include "HudScales.h"
#include "HudSpatialTransform.h"
#include "mfd/control/UserSpaceProjector.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace hud
{
namespace
{
constexpr float kDegreesToRadians = 0.017453292519943295f;
constexpr float kRadiansToDegrees = 57.29577951308232f;
constexpr float kFeetToMeters = 0.3048f;
constexpr float kMetersToFeet = 3.280839895013123f;
constexpr float kMetersPerSecondToKnots = 1.94384449f;
constexpr float kNauticalMileToMeters = 1852.0f;
constexpr float kMetersToNauticalMiles = 1.0f / kNauticalMileToMeters;
constexpr float kMetersPerSecondToFeetPerMinute = 196.850394f;
constexpr float kSeaLevelMachMetersPerSecond = 340.294f;
constexpr float kDefaultTargetWingspanMeters = 35.0f * kFeetToMeters;

// --- Single HUD angular projection model -------------------------------------
// One explicit field of view drives every conformal symbol (pitch ladder,
// target/radar cues, missile cues and A-G cues). Changing the HUD field of view
// is done here and nowhere else.
//
// Product decision: a 30-degree total vertical field of view for the pitch
// ladder reduces the visual saturation of the previous ~58-degree scale. At
// level flight only the +/-15 degree bars reach the aperture, so the +/-20,
// +/-25 and +/-30 bars are no longer drawn.
constexpr float kHudPitchLadderVerticalFovDeg = 30.0f;
constexpr float kHudConformalVerticalFovDeg = 30.0f;
constexpr float kHudConformalHorizontalFovDeg = 30.0f;
// Half the field of view maps to this half-extent. The glass is centered below
// the boresight (see HudLayout.h), so its edges are at +/-15 degrees in azimuth
// and at +7.5/-22.5 degrees in elevation.
constexpr float kHudConformalHalfWidthUnits = 1.0f;
constexpr float kHudConformalHalfHeightUnits = 1.0f;
constexpr float kHudGlassTopY = detail::kHudGlassCenterY + detail::kHudGlassHalfExtent;
constexpr float kHudGlassBottomY = detail::kHudGlassCenterY - detail::kHudGlassHalfExtent;
// HUD units per degree. Horizontal and vertical are equal, giving conformal
// symbols the 1:1 angular scale required by the BMS attitude bars.
constexpr float kHudUnitsPerHorizontalDegree =
    kHudConformalHalfWidthUnits / (kHudConformalHorizontalFovDeg * 0.5f);
constexpr float kHudUnitsPerVerticalDegree =
    kHudConformalHalfHeightUnits / (kHudConformalVerticalFovDeg * 0.5f);
// The pitch ladder shares the vertical conformal scale over its 2.0-unit height.
constexpr float kPitchToHudUnits =
    (2.0f * kHudConformalHalfHeightUnits) / kHudPitchLadderVerticalFovDeg;

// The true horizon is drawn while its nearest point stays this close to the
// middle of the glass. Beyond, the ghost horizon stays on a circle of 8 degrees.
constexpr float kHudHorizonLimit = 0.72f;
constexpr float kGhostHorizonRadius = 8.0f * kPitchToHudUnits;
constexpr float kFunnelGeometryEpsilon = 0.000001f;
// The Level-II funnel must remain recognizable when a physically short or
// abruptly changing ballistic history is projected into the finite HUD page.
// These bounds affect only its display mechanization; physical endpoint widths
// still come from target wingspan and the 600/3000-foot slant ranges.
constexpr float kMinimumFunnelAxisLengthHudUnits = 0.24f;
constexpr float kMaximumFunnelAxisLengthHudUnits = 0.72f;
constexpr float kMaximumNearStationOffsetHudUnits = 0.16f;
constexpr float kMaximumFunnelBendFraction = 0.18f;
constexpr float kMinimumFunnelControlProgress = 0.20f;
constexpr float kMaximumFunnelControlProgress = 0.80f;
constexpr float kFunnelBallisticDirectionWeight = 0.10f;
constexpr float kMinimumFunnelWidthReductionFraction = 0.01f;
constexpr float kMaximumFunnelHalfWidthHudUnits = 0.40f;
constexpr float kFunnelApertureMarginHudUnits = 0.02f;
// The flight path marker stays between the airspeed and altitude scales.
constexpr float kFpmHorizontalLimitHudUnits = 0.50f;
constexpr float kFpmTopLimitY = 0.42f;
constexpr float kFpmBottomLimitY = -1.30f;
// Zenith and nadir are drawn only where the pitch ladder is.
constexpr float kPoleSymbolHalfWidth = 0.45f;
constexpr float kPoleSymbolHalfHeight = 0.66f;
constexpr float kRollCaretLimitDegrees = 45.0f;

constexpr float kFeetPerNauticalMile = 6076.115f;
constexpr float kShortRangeCueFeet = 12000.0f;
constexpr float kDefaultMissileReticleRadiusMils = 32.5f;
constexpr float kMinimumMissileReticleRadiusMils = 5.0f;
constexpr float kMaximumMissileReticleRadiusMils = 60.0f;
// Reticle centers below the gun bore cross, on the symbol scale: an infrared
// seeker is caged about 3 degrees (52 mR) down; the steering circle of a
// radar-guided missile sits about 93 mR down, clear of the flight path marker.
constexpr float kInfraredReticleDropMils = 52.0f;
constexpr float kRadarReticleDropMils = 93.0f;
constexpr float kLocatorAngleOffsetMils = 50.0f;

// Vertical bounds of the EEGS pippers, inside the glass.
constexpr float kGunCueTopY = 0.44f;
constexpr float kGunCueBottomY = -1.40f;

constexpr float kReleaseCueSeconds = 10.0f;
constexpr float kReleaseCueTravel = 0.28f;
constexpr float kSteeringLineUpperLength = 0.42f;
constexpr float kSteeringLineLowerLength = 0.55f;
constexpr float kMaximumSteeringOffset = 0.45f;
constexpr float kMaximumGreatCircleOffset = 0.25f;
constexpr float kCoincidentSymbolDistance = 0.10f;
constexpr float kFedsCycleSeconds = 1.2f;
constexpr float kIlsUnitsPerDot = 0.08f;
constexpr float kIlsCommandUnitsPerDot = 0.065f;
constexpr float kBracketMiddleDepressionDegrees = 13.0f;
constexpr float kBracketLateralOffset = 0.20f;

float Clamp(const float value, const float low, const float high) noexcept
{
    return std::max(low, std::min(value, high));
}

// A finite value beyond this bound is treated like a non-finite one: its unit
// conversion could overflow, and no aircraft quantity comes close to it.
constexpr float kMaximumUsableInput = 1.0e9f;

float FiniteOr(const float value, const float fallback) noexcept
{
    return std::isfinite(value) && std::fabs(value) <= kMaximumUsableInput ? value : fallback;
}

float WrapDegrees360(float value) noexcept
{
    value = std::fmod(value, 360.0f);
    if (value < 0.0f)
    {
        value += 360.0f;
    }

    return value;
}

float NormalizeDegrees180(float value) noexcept
{
    value = std::fmod(value + 180.0f, 360.0f);
    if (value < 0.0f)
    {
        value += 360.0f;
    }

    return value - 180.0f;
}

float HorizontalSpeedMetersPerSecond(const AircraftInputSample& aircraft) noexcept
{
    const float north = FiniteOr(aircraft.northSpeedMps, 0.0f);
    const float east = FiniteOr(aircraft.eastSpeedMps, 0.0f);
    return std::sqrt(north * north + east * east);
}

float TrueSpeedMetersPerSecond(const AircraftInputSample& aircraft) noexcept
{
    const float horizontal = HorizontalSpeedMetersPerSecond(aircraft);
    const float down = FiniteOr(aircraft.downSpeedMps, 0.0f);
    return std::sqrt(horizontal * horizontal + down * down);
}

float FlightPathSlopeRadians(const AircraftInputSample& aircraft) noexcept
{
    const float horizontal = HorizontalSpeedMetersPerSecond(aircraft);
    if (horizontal < 0.01f)
    {
        return 0.0f;
    }

    return std::atan2(-FiniteOr(aircraft.downSpeedMps, 0.0f), horizontal);
}

HudVec2 RotateHudVector(const HudVec2 offset, const float degrees) noexcept
{
    const float radians = degrees * kDegreesToRadians;
    const float cosine = std::cos(radians);
    const float sine = std::sin(radians);
    return HudVec2 {
        offset.x * cosine - offset.y * sine,
        offset.x * sine + offset.y * cosine};
}

struct ProjectedFunnelStations
{
    static constexpr std::size_t kCapacity = kGunTrajectoryPointCount;
    std::array<HudVec2, kCapacity> centers {};
    std::array<float, kCapacity> halfWidths {};
    std::size_t count = 0U;
};

struct QuadraticHudCurve
{
    HudVec2 start {};
    HudVec2 control {};
    HudVec2 end {};
};

struct FunnelRails
{
    HudFunnelControlPoints left {};
    HudFunnelControlPoints right {};
};

HudVec2 AddHudVectors(const HudVec2 first, const HudVec2 second) noexcept
{
    return HudVec2 {first.x + second.x, first.y + second.y};
}

HudVec2 SubtractHudVectors(const HudVec2 first, const HudVec2 second) noexcept
{
    return HudVec2 {first.x - second.x, first.y - second.y};
}

HudVec2 ScaleHudVector(const HudVec2 value, const float scale) noexcept
{
    return HudVec2 {value.x * scale, value.y * scale};
}

float DotHudVectors(const HudVec2 first, const HudVec2 second) noexcept
{
    return first.x * second.x + first.y * second.y;
}

float HudVectorLength(const HudVec2 value) noexcept
{
    return std::sqrt(DotHudVectors(value, value));
}

HudVec2 NormalizeHudVectorOr(const HudVec2 value, const HudVec2 fallback) noexcept
{
    const float length = HudVectorLength(value);
    if (length <= kFunnelGeometryEpsilon)
    {
        return fallback;
    }

    return ScaleHudVector(value, 1.0f / length);
}

HudVec2 LimitHudVectorLength(const HudVec2 value, const float maximumLength) noexcept
{
    const float length = HudVectorLength(value);
    if (length <= maximumLength || length <= kFunnelGeometryEpsilon)
    {
        return value;
    }

    return ScaleHudVector(value, maximumLength / length);
}

mfd::UserSpaceProjector BuildAngularProjector() noexcept
{
    mfd::UserSpaceFrame frame;
    frame.userOrigin = mfd::Vec2 {0.0f, 0.0f};
    frame.pageAnchor = mfd::Vec2 {0.0f, 0.0f};
    frame.originRotationRadians = 0.0f;
    frame.pageUnitsPerUserUnit = 1.0f;
    frame.userXAxisInPage = mfd::Vec2 {1.0f, 0.0f};
    frame.userYAxisInPage = mfd::Vec2 {0.0f, 1.0f};
    return mfd::UserSpaceProjector(frame);
}

HudVec2 ProjectAnglesUnclamped(const float azimuthRad, const float elevationRad) noexcept
{
    const float horizontalHalfFovRad = kHudConformalHorizontalFovDeg * 0.5f * kDegreesToRadians;
    const float verticalHalfFovRad = kHudConformalVerticalFovDeg * 0.5f * kDegreesToRadians;
    const mfd::Vec2 page = BuildAngularProjector().ToPagePosition(mfd::Vec2 {
        FiniteOr(azimuthRad, 0.0f) / horizontalHalfFovRad * kHudConformalHalfWidthUnits,
        FiniteOr(elevationRad, 0.0f) / verticalHalfFovRad * kHudConformalHalfHeightUnits});
    return HudVec2 {page.x, page.y};
}

bool ProjectTrajectoryCenter(const GunTrajectoryPointNed& point,
                             const AircraftInputSample& aircraft,
                             HudVec2& center,
                             float& slantRangeMeters) noexcept
{
    if (!point.valid || !std::isfinite(point.northMeters) || !std::isfinite(point.eastMeters) ||
        !std::isfinite(point.downMeters))
    {
        return false;
    }
    const float north = point.northMeters;
    const float east = point.eastMeters;
    const float down = point.downMeters;
    const detail::BodyAngularDirection direction = detail::ResolveBodyAngularDirection(
        aircraft,
        detail::NedVector {north, east, down},
        0.001f);
    if (!direction.valid)
    {
        return false;
    }
    slantRangeMeters = std::sqrt(north * north + east * east + down * down);
    if (!std::isfinite(slantRangeMeters))
    {
        return false;
    }
    center = ProjectAnglesUnclamped(direction.azimuthRad, direction.elevationRad);
    return std::isfinite(center.x) && std::isfinite(center.y);
}

ProjectedFunnelStations BuildProjectedFunnelStations(const HudInputSample& input,
                                                      const float wingspanMeters) noexcept
{
    ProjectedFunnelStations stations;
    for (const GunTrajectoryPointNed& point : input.gunTrajectory.points)
    {
        HudVec2 center;
        float range = 0.0f;
        if (!ProjectTrajectoryCenter(point, input.aircraft, center, range))
        {
            continue;
        }

        const float halfAngle = std::atan2(wingspanMeters * 0.5f, std::max(range, 1.0f));
        const float projectedHalfWidth = halfAngle /
            (kHudConformalHorizontalFovDeg * 0.5f * kDegreesToRadians) *
            kHudConformalHalfWidthUnits;
        stations.centers[stations.count] = center;
        stations.halfWidths[stations.count] = Clamp(
            projectedHalfWidth,
            kFunnelGeometryEpsilon,
            kMaximumFunnelHalfWidthHudUnits);
        ++stations.count;
    }

    return stations;
}

QuadraticHudCurve FitQuadraticCenterline(const ProjectedFunnelStations& stations) noexcept
{
    QuadraticHudCurve curve;
    curve.start = stations.centers[0];
    curve.end = stations.centers[stations.count - 1U];
    curve.control = ScaleHudVector(AddHudVectors(curve.start, curve.end), 0.5f);
    if (stations.count <= 2U)
    {
        return curve;
    }

    HudVec2 weightedResidual {};
    float squaredBasisSum = 0.0f;
    for (std::size_t index = 1U; index + 1U < stations.count; ++index)
    {
        const float t = static_cast<float>(index) / static_cast<float>(stations.count - 1U);
        const float oneMinusT = 1.0f - t;
        const float controlBasis = 2.0f * oneMinusT * t;
        const HudVec2 endpointContribution = AddHudVectors(
            ScaleHudVector(curve.start, oneMinusT * oneMinusT),
            ScaleHudVector(curve.end, t * t));
        const HudVec2 residual = SubtractHudVectors(
            stations.centers[index],
            endpointContribution);
        weightedResidual = AddHudVectors(
            weightedResidual,
            ScaleHudVector(residual, controlBasis));
        squaredBasisSum += controlBasis * controlBasis;
    }

    if (squaredBasisSum > kFunnelGeometryEpsilon)
    {
        curve.control = ScaleHudVector(weightedResidual, 1.0f / squaredBasisSum);
    }

    return curve;
}

HudVec2 GravityLeadDirection(const AircraftInputSample& aircraft) noexcept
{
    const float roll = FiniteOr(aircraft.rollRad, 0.0f);
    return HudVec2 {std::sin(roll), -std::cos(roll)};
}

QuadraticHudCurve ConstrainFunnelCenterline(const QuadraticHudCurve& fitted,
                                            const AircraftInputSample& aircraft) noexcept
{
    QuadraticHudCurve constrained;
    const HudVec2 gravityDirection = GravityLeadDirection(aircraft);
    const HudVec2 rawAxis = SubtractHudVectors(fitted.end, fitted.start);
    const float rawAxisLength = HudVectorLength(rawAxis);
    const HudVec2 rawAxisDirection = NormalizeHudVectorOr(rawAxis, gravityDirection);
    const float ballisticConfidence = Clamp(
        rawAxisLength / kMinimumFunnelAxisLengthHudUnits,
        0.0f,
        1.0f);
    const HudVec2 axisDirection = NormalizeHudVectorOr(
        AddHudVectors(
            gravityDirection,
            ScaleHudVector(
                rawAxisDirection,
                kFunnelBallisticDirectionWeight * ballisticConfidence)),
        gravityDirection);

    constrained.start = LimitHudVectorLength(
        fitted.start,
        kMaximumNearStationOffsetHudUnits);
    const float constrainedAxisLength = Clamp(
        rawAxisLength,
        kMinimumFunnelAxisLengthHudUnits,
        kMaximumFunnelAxisLengthHudUnits);
    constrained.end = AddHudVectors(
        constrained.start,
        ScaleHudVector(axisDirection, constrainedAxisLength));

    const HudVec2 rightNormal {-axisDirection.y, axisDirection.x};
    float controlProgress = 0.5f;
    float scaledBend = 0.0f;
    if (rawAxisLength > kFunnelGeometryEpsilon)
    {
        const HudVec2 rawRightNormal {-rawAxisDirection.y, rawAxisDirection.x};
        const HudVec2 rawControlOffset = SubtractHudVectors(fitted.control, fitted.start);
        const float fittedControlProgress = Clamp(
            DotHudVectors(rawControlOffset, rawAxisDirection) / rawAxisLength,
            kMinimumFunnelControlProgress,
            kMaximumFunnelControlProgress);
        controlProgress = 0.5f +
            (fittedControlProgress - 0.5f) * ballisticConfidence;
        scaledBend = DotHudVectors(rawControlOffset, rawRightNormal) *
            (constrainedAxisLength /
             std::max(rawAxisLength, kMinimumFunnelAxisLengthHudUnits)) *
            ballisticConfidence;
    }

    const float maximumBend = constrainedAxisLength * kMaximumFunnelBendFraction;
    scaledBend = Clamp(scaledBend, -maximumBend, maximumBend);
    constrained.control = AddHudVectors(
        AddHudVectors(
            constrained.start,
            ScaleHudVector(axisDirection, constrainedAxisLength * controlProgress)),
        ScaleHudVector(rightNormal, scaledBend));
    return constrained;
}

HudFunnelControlPoints ElevateQuadraticToQuartic(const QuadraticHudCurve& curve) noexcept
{
    HudFunnelControlPoints controls {};
    controls[0] = curve.start;
    controls[1] = ScaleHudVector(AddHudVectors(curve.start, curve.control), 0.5f);
    controls[2] = AddHudVectors(
        AddHudVectors(
            ScaleHudVector(curve.start, 1.0f / 6.0f),
            ScaleHudVector(curve.control, 2.0f / 3.0f)),
        ScaleHudVector(curve.end, 1.0f / 6.0f));
    controls[3] = ScaleHudVector(AddHudVectors(curve.control, curve.end), 0.5f);
    controls[4] = curve.end;
    return controls;
}

float NearestApertureTranslation(const float minimumValue,
                                 const float maximumValue,
                                 const float minimumAllowed,
                                 const float maximumAllowed) noexcept
{
    const float minimumTranslation = minimumAllowed - minimumValue;
    const float maximumTranslation = maximumAllowed - maximumValue;
    if (minimumTranslation > maximumTranslation)
    {
        return (minimumTranslation + maximumTranslation) * 0.5f;
    }

    return Clamp(0.0f, minimumTranslation, maximumTranslation);
}

HudVec2 FunnelApertureTranslation(const FunnelRails& rails,
                                  const HudVec2 anchor) noexcept
{
    float minimumX = rails.left[0].x;
    float maximumX = rails.left[0].x;
    float minimumY = rails.left[0].y;
    float maximumY = rails.left[0].y;
    for (std::size_t index = 0U; index < rails.left.size(); ++index)
    {
        minimumX = std::min(minimumX, std::min(rails.left[index].x, rails.right[index].x));
        maximumX = std::max(maximumX, std::max(rails.left[index].x, rails.right[index].x));
        minimumY = std::min(minimumY, std::min(rails.left[index].y, rails.right[index].y));
        maximumY = std::max(maximumY, std::max(rails.left[index].y, rails.right[index].y));
    }

    const float horizontalLimit =
        kHudConformalHalfWidthUnits - kFunnelApertureMarginHudUnits;
    const float upperLimit = kHudGlassTopY - kFunnelApertureMarginHudUnits;
    const float lowerLimit = kHudGlassBottomY + kFunnelApertureMarginHudUnits;
    return HudVec2 {
        NearestApertureTranslation(
            minimumX,
            maximumX,
            -horizontalLimit - anchor.x,
            horizontalLimit - anchor.x),
        NearestApertureTranslation(
            minimumY,
            maximumY,
            lowerLimit - anchor.y,
            upperLimit - anchor.y)};
}

void TranslateFunnelRails(FunnelRails& rails, const HudVec2 translation) noexcept
{
    for (std::size_t index = 0U; index < rails.left.size(); ++index)
    {
        rails.left[index] = AddHudVectors(rails.left[index], translation);
        rails.right[index] = AddHudVectors(rails.right[index], translation);
    }
}

FunnelRails BuildConstrainedFunnelRails(const ProjectedFunnelStations& stations,
                                        const AircraftInputSample& aircraft) noexcept
{
    FunnelRails rails;
    const QuadraticHudCurve fittedCenterline = FitQuadraticCenterline(stations);
    const QuadraticHudCurve centerline = ConstrainFunnelCenterline(
        fittedCenterline,
        aircraft);
    const HudFunnelControlPoints centerControls = ElevateQuadraticToQuartic(centerline);
    const HudVec2 axisDirection = NormalizeHudVectorOr(
        SubtractHudVectors(centerline.end, centerline.start),
        GravityLeadDirection(aircraft));
    const HudVec2 rightNormal {-axisDirection.y, axisDirection.x};
    const float nearHalfWidth = std::max(
        stations.halfWidths[0],
        kFunnelGeometryEpsilon * 2.0f);
    const float minimumWidthReduction = std::max(
        kFunnelGeometryEpsilon,
        nearHalfWidth * kMinimumFunnelWidthReductionFraction);
    const float maximumFarHalfWidth = std::max(
        kFunnelGeometryEpsilon,
        nearHalfWidth - minimumWidthReduction);
    const float farHalfWidth = Clamp(
        stations.halfWidths[stations.count - 1U],
        kFunnelGeometryEpsilon,
        maximumFarHalfWidth);

    for (std::size_t index = 0U; index < centerControls.size(); ++index)
    {
        const float t = static_cast<float>(index) /
            static_cast<float>(centerControls.size() - 1U);
        const float halfWidth = nearHalfWidth + (farHalfWidth - nearHalfWidth) * t;
        const HudVec2 halfWidthOffset = ScaleHudVector(rightNormal, halfWidth);
        rails.left[index] = SubtractHudVectors(centerControls[index], halfWidthOffset);
        rails.right[index] = AddHudVectors(centerControls[index], halfWidthOffset);
    }
    // Keep the complete convex hull inside the glass. This prevents the
    // otherwise valid inverted funnel from disappearing beyond the top edge,
    // which is close to the Gun Bore Cross.
    const HudVec2 apertureTranslation = FunnelApertureTranslation(
        rails,
        detail::GunBoreCrossHudPosition());
    TranslateFunnelRails(rails, apertureTranslation);
    return rails;
}

// Weapon-specific facts (launch zone, time of flight, labels, quantities and
// per-weapon symbol scale) are caller-resolved inputs of `WeaponInputSample`.
// The projection only sanitizes them before use, so the HUD runtime never
// embeds airframe- or client-specific armament models.
float SanitizedMissileDiamondScale(const float scale) noexcept
{
    const float finiteScale = FiniteOr(scale, 1.0f);
    return finiteScale > 0.0f ? finiteScale : 1.0f;
}

float SanitizedNonNegative(const float value) noexcept
{
    return std::max(FiniteOr(value, 0.0f), 0.0f);
}

LaunchZone SanitizedLaunchZone(const LaunchZone& launchZone) noexcept
{
    LaunchZone zone = launchZone;
    zone.rmax1Nm = SanitizedNonNegative(zone.rmax1Nm);
    zone.rmax2Nm = SanitizedNonNegative(zone.rmax2Nm);
    zone.rmin2Nm = SanitizedNonNegative(zone.rmin2Nm);
    zone.rmin1Nm = SanitizedNonNegative(zone.rmin1Nm);
    return zone;
}

// Moves the ladder along the horizon so that its center gap stays on the flight
// path marker, and splits the horizon into its true and ghost presentations.
void PlaceHorizonAndLadder(HudAttitudeFrame& frame, const bool flightPathValid) noexcept
{
    // A right bank raises the right end of the horizon, hence the positive sign.
    const float rotationDegrees = frame.displayRollDegrees;
    const HudVec2 alongHorizon = RotateHudVector(HudVec2 {1.0f, 0.0f}, rotationDegrees);
    const HudVec2 towardZenith = RotateHudVector(HudVec2 {0.0f, 1.0f}, rotationDegrees);
    const HudVec2 horizonBelowBoresight =
        ScaleHudVector(towardZenith, -frame.displayPitchDegrees * kPitchToHudUnits);
    const float lateralSlide = flightPathValid ? DotHudVectors(frame.fpmPosition, alongHorizon) : 0.0f;

    frame.ladderPosition = AddHudVectors(horizonBelowBoresight, ScaleHudVector(alongHorizon, lateralSlide));
    frame.ladderRotationDegrees = rotationDegrees;
    frame.trueHorizonPosition = frame.ladderPosition;
    frame.trueHorizonRotationDegrees = rotationDegrees;

    const HudVec2 glassCenter {0.0f, detail::kHudGlassCenterY};
    const float horizonDistance =
        DotHudVectors(SubtractHudVectors(horizonBelowBoresight, glassCenter), towardZenith);
    frame.trueHorizonVisible = std::fabs(horizonDistance) <= kHudHorizonLimit;
    frame.ghostHorizonVisible = !frame.trueHorizonVisible;
    const float ghostDistance = horizonDistance < 0.0f ? -kGhostHorizonRadius : kGhostHorizonRadius;
    frame.ghostHorizonPosition = AddHudVectors(glassCenter, ScaleHudVector(towardZenith, ghostDistance));
    frame.ghostHorizonRotationDegrees = rotationDegrees;
}

bool IsPoleSymbolInsideGlass(const HudVec2 position) noexcept
{
    return std::fabs(position.x) <= kPoleSymbolHalfWidth &&
        std::fabs(position.y - detail::kHudGlassCenterY) <= kPoleSymbolHalfHeight;
}

HudAttitudeFrame ResolveHudAttitude(const AircraftInputSample& aircraftInput) noexcept
{
    const AircraftState aircraft = BuildAircraftStateForHud(aircraftInput);
    HudAttitudeFrame frame;

    float displayPitch = NormalizeDegrees180(aircraft.pitchDegrees);
    float displayRoll = NormalizeDegrees180(aircraft.rollDegrees);
    if (displayPitch > 90.0f)
    {
        displayPitch = 180.0f - displayPitch;
        displayRoll = NormalizeDegrees180(displayRoll + 180.0f);
        frame.inverted = true;
    }
    else if (displayPitch < -90.0f)
    {
        displayPitch = -180.0f - displayPitch;
        displayRoll = NormalizeDegrees180(displayRoll + 180.0f);
        frame.inverted = true;
    }

    frame.displayPitchDegrees = displayPitch;
    frame.displayRollDegrees = displayRoll;

    const detail::BodyAngularDirection flightPathDirection =
        detail::ResolveAircraftVelocityDirection(aircraftInput);
    if (flightPathDirection.valid)
    {
        const HudVec2 fpmRawPosition = ProjectAnglesUnclamped(
            flightPathDirection.azimuthRad,
            flightPathDirection.elevationRad);
        frame.fpmPosition = HudVec2 {
            Clamp(
                fpmRawPosition.x,
                -kFpmHorizontalLimitHudUnits,
                kFpmHorizontalLimitHudUnits),
            Clamp(fpmRawPosition.y, kFpmBottomLimitY, kFpmTopLimitY)};
        frame.fpmLimited =
            std::fabs(fpmRawPosition.x) > kFpmHorizontalLimitHudUnits ||
            fpmRawPosition.y > kFpmTopLimitY ||
            fpmRawPosition.y < kFpmBottomLimitY;
    }
    PlaceHorizonAndLadder(frame, flightPathDirection.valid);
    frame.bankAngleIndicatorPosition = frame.fpmPosition;
    frame.bankAngleIndicatorRotationDegrees = displayRoll;
    frame.rollCaretRotationDegrees = Clamp(displayRoll, -kRollCaretLimitDegrees, kRollCaretLimitDegrees);
    frame.zenithPosition = AddHudVectors(
        frame.ladderPosition,
        RotateHudVector(ProjectPitchOffsetToHud(90.0f), frame.ladderRotationDegrees));
    frame.zenithVisible = IsPoleSymbolInsideGlass(frame.zenithPosition);
    frame.nadirPosition = AddHudVectors(
        frame.ladderPosition,
        RotateHudVector(ProjectPitchOffsetToHud(-90.0f), frame.ladderRotationDegrees));
    frame.nadirVisible = IsPoleSymbolInsideGlass(frame.nadirPosition);
    frame.levelRecoveryVisible =
        frame.inverted ||
        (aircraft.radarAltitudeFeet < 1500.0f && aircraft.verticalSpeedFpm < -2500.0f);

    return frame;
}

bool IsRadarAltitudeVisible(const AircraftState& aircraft, const HudAttitudeFrame& attitude) noexcept
{
    if (aircraft.radarAltitudeFeet <= 0.0f)
    {
        return false;
    }

    const float absPitch = std::fabs(attitude.displayPitchDegrees);
    const float absRoll = std::fabs(attitude.displayRollDegrees);
    if (aircraft.radarAltitudeFeet < 5000.0f)
    {
        return absPitch <= 30.0f && absRoll <= 90.0f;
    }

    return absPitch <= 10.0f && absRoll <= 75.0f;
}

HudAirDataFrame BuildAirDataFrame(const AircraftInputSample& aircraftInput,
                                  const HudAttitudeFrame& attitude,
                                  const bool fineAltitudeScale) noexcept
{
    const AircraftState aircraft = BuildAircraftStateForHud(aircraftInput);
    HudAirDataFrame frame;
    frame.radarAltitudeVisible = IsRadarAltitudeVisible(aircraft, attitude);
    frame.verticalVelocityCueY = Clamp(aircraft.verticalSpeedFpm / 6000.0f * 0.40f, -0.40f, 0.40f);

    const float energyCueOffset = Clamp(std::fabs(aircraft.energyRate) * 0.028f, 0.075f, 0.155f);
    frame.energyChevronUpVisible = aircraft.energyRate > 0.45f;
    frame.energyChevronDownVisible = aircraft.energyRate < -0.45f;
    frame.energyChevronUpPosition =
        HudVec2 {attitude.fpmPosition.x, Clamp(attitude.fpmPosition.y + energyCueOffset, -0.50f, 0.56f)};
    frame.energyChevronDownPosition =
        HudVec2 {attitude.fpmPosition.x, Clamp(attitude.fpmPosition.y - energyCueOffset, -0.56f, 0.50f)};

    const float calibratedAirspeedMps = FiniteOr(aircraftInput.calibratedAirspeedMps, 0.0f);
    frame.calibratedAirspeedShown = calibratedAirspeedMps > 0.0f;
    frame.displayedSpeedKts =
        frame.calibratedAirspeedShown ? calibratedAirspeedMps * kMetersPerSecondToKnots : aircraft.speedKts;
    frame.fineAltitudeScale = fineAltitudeScale;
    frame.speedScale = detail::BuildSpeedScale(frame.displayedSpeedKts);
    frame.altitudeScale = detail::BuildAltitudeScale(aircraft.altitudeFeet, fineAltitudeScale);
    frame.headingScale = detail::BuildHeadingScale(aircraft.headingDegrees);
    return frame;
}

// Single conformal projector: every boresight-relative symbol goes through this
// helper, so the HUD keeps one angular scale and one field-of-view rule.
ProjectedHudPoint ProjectConformalPoint(const float azimuthRad, const float elevationRad) noexcept
{
    const float safeAzimuthRad = FiniteOr(azimuthRad, 0.0f);
    const float safeElevationRad = FiniteOr(elevationRad, 0.0f);
    const float azimuthDeg = safeAzimuthRad * kRadiansToDegrees;
    const float elevationDeg = safeElevationRad * kRadiansToDegrees;
    const HudVec2 raw = ProjectAnglesUnclamped(safeAzimuthRad, safeElevationRad);
    const float rawX = raw.x;
    const float rawY = raw.y;
    const float x = Clamp(rawX, -kHudConformalHalfWidthUnits, kHudConformalHalfWidthUnits);
    const float y = Clamp(rawY, kHudGlassBottomY, kHudGlassTopY);

    ProjectedHudPoint point;
    point.position = HudVec2 {x, y};
    point.insideFov =
        std::fabs(azimuthDeg) <= kHudConformalHorizontalFovDeg * 0.5f &&
        elevationDeg <= kHudGlassTopY / kHudUnitsPerVerticalDegree &&
        elevationDeg >= kHudGlassBottomY / kHudUnitsPerVerticalDegree;
    point.limited = x != rawX || y != rawY;
    return point;
}

ProjectedHudPoint ProjectTargetToHud(const TargetInputSample& target) noexcept
{
    return ProjectConformalPoint(target.azimuthRad, target.elevationRad);
}

// Line from the gun bore cross toward a direction outside the field of view.
HudTargetLocator BuildTargetLocator(const float azimuthRad, const float elevationRad) noexcept
{
    HudTargetLocator locator;
    const float azimuth = FiniteOr(azimuthRad, 0.0f);
    const float elevation = FiniteOr(elevationRad, 0.0f);
    // Direction cosines of the target in body axes: right, up and forward.
    const float right = std::sin(azimuth) * std::cos(elevation);
    const float up = std::sin(elevation);
    const float forward = std::cos(azimuth) * std::cos(elevation);
    const float offBoresight = std::sqrt(right * right + up * up);
    const HudVec2 direction = NormalizeHudVectorOr(HudVec2 {right, up}, HudVec2 {0.0f, 1.0f});

    locator.rotationDegrees = std::atan2(-direction.x, direction.y) * kRadiansToDegrees;
    locator.angleDegrees = std::atan2(offBoresight, forward) * kRadiansToDegrees;
    locator.anglePosition = AddHudVectors(
        detail::GunBoreCrossHudPosition(),
        HudVec2 {
            direction.x * kLocatorAngleOffsetMils * detail::kHudSymbolUnitsPerMil + 0.07f,
            direction.y * kLocatorAngleOffsetMils * detail::kHudSymbolUnitsPerMil});
    return locator;
}

bool IsWeaponArmedForHud(const WeaponInputSample& weapon) noexcept
{
    return weapon.masterArm || weapon.simulateMode;
}

bool IsAirToAirMissileMode(const WeaponInputSample& weapon) noexcept
{
    if (weapon.masterMode != HudMasterMode::AirToAir)
    {
        return false;
    }

    return weapon.weaponMode == HudWeaponMode::AirToAirMissile || weapon.weaponMode == HudWeaponMode::None;
}

// Reticle, aspect caret and short-range tick. The caret angle is the target
// aspect angle, clockwise from the top: a target flying away is at 12 o'clock.
void BuildMissileReticle(const HudInputSample& input, const float targetRangeFeet, HudWeaponFrame& frame) noexcept
{
    const WeaponInputSample& weapon = input.weapon;
    const float requestedRadiusMils = FiniteOr(weapon.missileReticleRadiusMils, 0.0f);
    const float radiusMils = requestedRadiusMils > 0.0f
        ? Clamp(requestedRadiusMils, kMinimumMissileReticleRadiusMils, kMaximumMissileReticleRadiusMils)
        : kDefaultMissileReticleRadiusMils;
    const float dropMils = weapon.radarGuidedMissile ? kRadarReticleDropMils : kInfraredReticleDropMils;
    frame.missileCircleRadius = radiusMils * detail::kHudSymbolUnitsPerMil;
    frame.missileCirclePosition = SubtractHudVectors(
        detail::GunBoreCrossHudPosition(),
        HudVec2 {0.0f, dropMils * detail::kHudSymbolUnitsPerMil});

    const float aspectDegrees = BuildTargetStateForHud(input.target).aspectDegrees;
    frame.targetAspectVisible = frame.targetVisible;
    frame.targetAspectRotationDegrees = -aspectDegrees;
    frame.targetAspectPosition = AddHudVectors(
        frame.missileCirclePosition,
        RotateHudVector(HudVec2 {0.0f, frame.missileCircleRadius}, -aspectDegrees));

    frame.shortRangeCueVisible =
        frame.targetVisible && !weapon.radarGuidedMissile && targetRangeFeet <= kShortRangeCueFeet;
    frame.shortRangeRotationDegrees =
        -360.0f * Clamp(targetRangeFeet / kShortRangeCueFeet, 0.0f, 1.0f);
}

HudWeaponFrame BuildWeaponFrame(const HudInputSample& input) noexcept
{
    HudWeaponFrame frame;
    frame.airToAirVisible = IsAirToAirMissileMode(input.weapon) && IsWeaponArmedForHud(input.weapon);
    // A target outside the HUD field of view is clamped to the edge and flagged
    // as limited, not hidden: BMS keeps the AIM-120 diamond at the FOV edge and
    // overlays a geometric limit-X on it.
    const ProjectedHudPoint targetPoint = ProjectTargetToHud(input.target);
    frame.targetVisible = frame.airToAirVisible && input.target.valid;
    frame.targetPosition = targetPoint.position;
    frame.targetLimited = frame.targetVisible && !targetPoint.insideFov;
    frame.missileDiamondLimited = frame.targetLimited;
    frame.missileLimitXVisible = frame.targetLimited;
    frame.missileLimitXPosition = frame.targetPosition;
    frame.missileDiamondPosition = frame.targetPosition;
    frame.missileDiamondScale = SanitizedMissileDiamondScale(input.weapon.missileDiamondScale);
    frame.missileDiamondTicksVisible = frame.targetVisible && input.weapon.radarGuidedMissile;
    frame.attackSteeringCueVisible = frame.missileDiamondTicksVisible;
    // The launch zone and time of flight are avionics facts computed by the
    // caller; the projection only positions the range cue on the DLZ scale.
    frame.launchZone = SanitizedLaunchZone(input.weapon.launchZone);
    frame.dynamicLaunchZoneVisible = frame.targetVisible;
    frame.rangeCueVisible = frame.targetVisible;
    const TargetState target = BuildTargetStateForHud(input.target);
    frame.launchZoneScale = detail::BuildLaunchZoneScale(frame.launchZone, target.rangeNm);
    frame.rangeCuePosition = HudVec2 {0.0f, frame.launchZoneScale.targetRangeOffset};
    frame.closureKts = target.closureKts;
    frame.breakXVisible = frame.airToAirVisible && input.target.valid && frame.launchZone.tooClose;
    frame.missileCircleVisible = frame.airToAirVisible;
    BuildMissileReticle(input, target.rangeNm * kFeetPerNauticalMile, frame);
    // The steering cue shows the lead still to fly, inside the steering circle.
    const HudVec2 steeringError = ScaleHudVector(
        SubtractHudVectors(frame.targetPosition, detail::GunBoreCrossHudPosition()),
        0.5f);
    frame.attackSteeringCuePosition = AddHudVectors(
        frame.missileCirclePosition,
        LimitHudVectorLength(steeringError, frame.missileCircleRadius));
    frame.targetLocator = BuildTargetLocator(input.target.azimuthRad, input.target.elevationRad);
    frame.targetLocator.visible = frame.targetLimited;
    frame.selectedMissileTimeOfFlightSeconds =
        SanitizedNonNegative(input.weapon.selectedMissileTimeOfFlightSeconds);

    frame.missileInFlight = input.weapon.missileInFlight;
    frame.activeMissileTimeRemainingSeconds = input.weapon.activeMissileTimeRemainingSeconds;
    frame.activeMissilePhase = input.weapon.activeMissilePhase;

    if (input.weapon.selectedWeaponQuantity <= 0)
    {
        frame.rangeCueVisible = false;
    }

    return frame;
}

HudVec2 InterpolateHudVectors(const HudVec2 first, const HudVec2 second, const float ratio) noexcept
{
    return AddHudVectors(ScaleHudVector(first, 1.0f - ratio), ScaleHudVector(second, ratio));
}

// De Casteljau evaluation: the dots sit exactly on the rendered Bezier rail.
HudVec2 EvaluateFunnelRail(HudFunnelControlPoints points, const float parameter) noexcept
{
    for (std::size_t remaining = points.size() - 1U; remaining > 0U; --remaining)
    {
        for (std::size_t index = 0U; index < remaining; ++index)
        {
            points[index] = InterpolateHudVectors(points[index], points[index + 1U], parameter);
        }
    }
    return points[0];
}

// Three dot pairs run down the funnel, evenly spaced, one funnel length per cycle.
void PlaceFedsOnRails(const float elapsedSeconds, HudGunFrame& frame) noexcept
{
    constexpr std::size_t kPairCount = kHudFedsDotCount / 2U;
    const float cycles = std::fabs(FiniteOr(elapsedSeconds, 0.0f)) / kFedsCycleSeconds;
    const float phase = cycles - std::floor(cycles);
    for (std::size_t pair = 0U; pair < kPairCount; ++pair)
    {
        const float parameter = std::fmod(
            phase + (static_cast<float>(pair) + 0.5f) / static_cast<float>(kPairCount),
            1.0f);
        frame.fedsPositions[pair * 2U] = EvaluateFunnelRail(frame.eegsFunnelLeftControlPoints, parameter);
        frame.fedsPositions[pair * 2U + 1U] = EvaluateFunnelRail(frame.eegsFunnelRightControlPoints, parameter);
    }
}

HudGunFrame BuildGunFrame(const HudInputSample& input) noexcept
{
    HudGunFrame frame;
    const bool armed = IsWeaponArmedForHud(input.weapon);
    const bool airToAirGun =
        input.weapon.masterMode == HudMasterMode::AirToAir &&
        input.weapon.weaponMode == HudWeaponMode::AirToAirGun &&
        input.weapon.gunMode == HudGunMode::Eegs &&
        armed &&
        input.weapon.gunRoundsRemaining > 0;
    const bool strafeGun =
        input.weapon.masterMode == HudMasterMode::AirToGround &&
        input.weapon.weaponMode == HudWeaponMode::AirToGroundStrafe &&
        input.weapon.gunMode == HudGunMode::Strafe &&
        armed &&
        input.weapon.gunRoundsRemaining > 0 &&
        input.airGround.valid;

    const ProjectedHudPoint targetPoint = ProjectTargetToHud(input.target);
    const HudVec2 targetPosition = targetPoint.position;
    frame.airToAirGunVisible = airToAirGun;
    frame.eegsFunnelVisible = airToAirGun && !input.weapon.targetLocked;
    frame.mrgsVisible = frame.eegsFunnelVisible;
    frame.fedsVisible = frame.eegsFunnelVisible && input.weapon.triggerHeld;
    // The locked target designator circle is conformal: when the track leaves the
    // field of view it is clamped to the edge and flagged, not hidden.
    frame.tdCircleVisible = airToAirGun && input.weapon.targetLocked && input.target.valid;
    frame.tdCirclePosition = targetPosition;
    frame.tdCircleLimited = frame.tdCircleVisible && !targetPoint.insideFov;
    frame.tdCircleLimitXVisible = frame.tdCircleLimited;
    frame.tdCircleLimitXPosition = targetPosition;
    frame.targetRangeFeet = std::max(FiniteOr(input.target.rangeMeters, 0.0f), 0.0f) * kMetersToFeet;
    frame.tdRangeArcDegrees = 360.0f * Clamp(frame.targetRangeFeet / kShortRangeCueFeet, 0.0f, 1.0f);

    // A neutral or non-finite wingspan input falls back to the authored HUD
    // default; the fallback is a projection concern, not part of the contract.
    const float providedWingspanMeters = FiniteOr(input.weapon.targetWingspanMeters, 0.0f);
    const float targetWingspanMeters =
        providedWingspanMeters > 0.0f ? providedWingspanMeters : kDefaultTargetWingspanMeters;
    const ProjectedFunnelStations funnelStations =
        BuildProjectedFunnelStations(input, targetWingspanMeters);
    frame.eegsFunnelVisible = frame.eegsFunnelVisible && funnelStations.count >= 2U;
    if (frame.eegsFunnelVisible)
    {
        // Both walls derive from one constrained quadratic centerline and one
        // transverse axis. Degree elevation preserves that centerline exactly
        // while matching the authored five-control-point primitive. A linearly
        // decreasing physical half-width makes crossings and twists impossible
        // for every rendered Bezier parameter.
        const FunnelRails rails = BuildConstrainedFunnelRails(
            funnelStations,
            input.aircraft);
        frame.eegsFunnelLeftControlPoints = rails.left;
        frame.eegsFunnelRightControlPoints = rails.right;
        PlaceFedsOnRails(input.aircraft.elapsedSeconds, frame);
    }
    frame.eegsFunnelScaleX = 1.0f;
    frame.eegsFunnelScaleY = 1.0f;
    // Control points are angular offsets from the gun line, which is also the
    // origin of the target cues: the funnel and the target share one reference.
    frame.eegsFunnelPosition = detail::GunBoreCrossHudPosition();
    frame.eegsFunnelRotationDegrees = 0.0f;

    frame.mrgsPosition = HudVec2 {0.0f, detail::kHudGlassCenterY - 0.44f};
    frame.mrgsRotationDegrees = frame.eegsFunnelRotationDegrees;

    if (frame.tdCircleVisible)
    {
        const float settlingOffset = 0.018f;
        frame.oneGPipperVisible = true;
        frame.oneGPipperPosition = HudVec2 {
            Clamp(targetPosition.x * 0.82f, -0.48f, 0.48f),
            Clamp(targetPosition.y - settlingOffset, kGunCueBottomY, kGunCueTopY)};
        frame.maxGPipperVisible = true;
        frame.maxGPipperPosition = HudVec2 {
            Clamp(targetPosition.x * 0.68f, -0.48f, 0.48f),
            Clamp(targetPosition.y - 0.12f, kGunCueBottomY, kGunCueTopY)};
        frame.outOfPlaneBarsVisible = true;
        frame.solutionCircleVisible = true;
        frame.solutionCirclePosition = HudVec2 {
            Clamp(targetPosition.x * 0.76f, -0.48f, 0.48f),
            Clamp(targetPosition.y - 0.070f, kGunCueBottomY, kGunCueTopY)};
        frame.batrVisible = input.weapon.triggerHeld;
        frame.batrPosition = frame.solutionCirclePosition;
    }

    const ProjectedHudPoint strafePipper = ProjectConformalPoint(
        input.airGround.pipperAzimuthRad, -FiniteOr(input.airGround.pipperDepressionRad, 0.0f));
    // The strafe pipper is conformal; when the aim point leaves the HUD field of
    // view it is clamped to the edge and flagged, not hidden. The current model
    // has no dedicated strafe limit-X reticle, so only the flag is exposed.
    frame.strafeVisible = strafeGun;
    frame.strafeSlantRangeFeet = std::max(FiniteOr(input.airGround.slantRangeMeters, 0.0f), 0.0f) * kMetersToFeet;
    frame.strafePipperPosition = strafePipper.position;
    frame.strafePipperLimited = frame.strafeVisible && !strafePipper.insideFov;
    // The in-range threshold is a caller-resolved fact; the runtime never
    // invents an ammunition default. A non-positive value hides the cue.
    const float strafeInRangeFeet = FiniteOr(input.weapon.strafeInRangeFeet, 0.0f);
    frame.strafeInRangeCueVisible =
        frame.strafeVisible && strafeInRangeFeet > 0.0f && frame.strafeSlantRangeFeet <= strafeInRangeFeet;
    // The bullet track stops 5 mR short of the pipper center.
    frame.bulletTrackStartPosition = detail::GunBoreCrossHudPosition();
    const HudVec2 track = SubtractHudVectors(frame.strafePipperPosition, frame.bulletTrackStartPosition);
    const float trackLength = std::max(HudVectorLength(track) - 5.0f * detail::kHudSymbolUnitsPerMil, 0.0f);
    frame.bulletTrackEndPosition = AddHudVectors(
        frame.bulletTrackStartPosition,
        LimitHudVectorLength(track, trackLength));
    return frame;
}

// Shortens a segment at both ends, so that a line touches two symbols without
// crossing them. Coincident symbols give a segment of zero length.
void TrimSegment(HudVec2& start, HudVec2& end, const float startMargin, const float endMargin) noexcept
{
    const HudVec2 segment = SubtractHudVectors(end, start);
    const float length = HudVectorLength(segment);
    if (length <= startMargin + endMargin)
    {
        end = start;
        return;
    }
    const HudVec2 direction = ScaleHudVector(segment, 1.0f / length);
    start = AddHudVectors(start, ScaleHudVector(direction, startMargin));
    end = SubtractHudVectors(end, ScaleHudVector(direction, endMargin));
}

void BuildReleasePointFrame(const HudInputSample& input,
                            const HudAttitudeFrame& attitude,
                            HudAirGroundFrame& frame) noexcept
{
    const AirGroundInputSample& airGround = input.airGround;
    frame.ccrpVisible =
        input.weapon.masterMode == HudMasterMode::AirToGround &&
        input.weapon.weaponMode == HudWeaponMode::AirToGroundCcrp &&
        IsWeaponArmedForHud(input.weapon) &&
        airGround.valid;
    const float targetElevationRad = -FiniteOr(airGround.targetDepressionRad, 0.0f);
    const ProjectedHudPoint target = ProjectConformalPoint(airGround.targetAzimuthRad, targetElevationRad);
    const bool targetAvailable = frame.ccrpVisible && airGround.targetCueVisible;
    frame.ccrpTargetVisible = targetAvailable && target.insideFov;
    frame.ccrpTargetPosition = target.position;
    frame.targetLocator = BuildTargetLocator(airGround.targetAzimuthRad, targetElevationRad);
    frame.targetLocator.visible = targetAvailable && !target.insideFov;

    // The steering line is vertical in the world, not in the aircraft.
    const float rotationDegrees = attitude.ladderRotationDegrees;
    const HudVec2 alongHorizon = RotateHudVector(HudVec2 {1.0f, 0.0f}, rotationDegrees);
    const HudVec2 towardZenith = RotateHudVector(HudVec2 {0.0f, 1.0f}, rotationDegrees);
    const float steeringOffset = Clamp(
        FiniteOr(airGround.steeringErrorRad, 0.0f) * kRadiansToDegrees * kHudUnitsPerHorizontalDegree,
        -kMaximumSteeringOffset,
        kMaximumSteeringOffset);
    const HudVec2 anchor = AddHudVectors(attitude.fpmPosition, ScaleHudVector(alongHorizon, steeringOffset));
    frame.steeringRotationDegrees = rotationDegrees;
    frame.steeringLineTop = AddHudVectors(anchor, ScaleHudVector(towardZenith, kSteeringLineUpperLength));
    frame.steeringLineBottom = SubtractHudVectors(anchor, ScaleHudVector(towardZenith, kSteeringLineLowerLength));

    const float timeToReleaseSeconds = FiniteOr(airGround.timeToReleaseSeconds, 0.0f);
    frame.releaseCueVisible =
        frame.ccrpVisible && timeToReleaseSeconds > 0.0f && timeToReleaseSeconds <= kReleaseCueSeconds;
    frame.releaseCuePosition = AddHudVectors(
        anchor,
        ScaleHudVector(
            towardZenith,
            Clamp(timeToReleaseSeconds / kReleaseCueSeconds, 0.0f, 1.0f) * kReleaseCueTravel));
}

HudAirGroundFrame BuildAirGroundFrame(const HudInputSample& input, const HudAttitudeFrame& attitude) noexcept
{
    HudAirGroundFrame frame;
    const bool ccipMode =
        input.weapon.masterMode == HudMasterMode::AirToGround &&
        input.weapon.weaponMode == HudWeaponMode::AirToGroundCcip &&
        IsWeaponArmedForHud(input.weapon) &&
        input.airGround.valid;
    // The CCIP pipper is conformal; when it reaches the total field-of-view edge
    // it is clamped there and a limit-X is overlaid, matching BMS, instead of the
    // pipper disappearing.
    const ProjectedHudPoint ccipPipper = ProjectConformalPoint(
        input.airGround.pipperAzimuthRad, -FiniteOr(input.airGround.pipperDepressionRad, 0.0f));
    frame.ccipVisible = ccipMode;
    frame.ccipPipperPosition = ccipPipper.position;
    frame.ccipPipperLimited = frame.ccipVisible && !ccipPipper.insideFov;
    frame.ccipLimitXVisible = frame.ccipPipperLimited;
    frame.ccipLimitXPosition = ccipPipper.position;
    frame.bombFallLineX = ProjectConformalPoint(input.airGround.fallLineAzimuthRad, 0.0f).position.x;
    const ProjectedHudPoint solutionCue = ProjectConformalPoint(
        input.airGround.fallLineAzimuthRad, -FiniteOr(input.airGround.solutionCueDepressionRad, 0.0f));
    frame.solutionCueVisible = frame.ccipVisible && input.airGround.solutionCueValid;
    frame.solutionCuePosition = solutionCue.position;
    frame.solutionCueLimited = frame.solutionCueVisible && !solutionCue.insideFov;
    const ProjectedHudPoint pullupCue = ProjectConformalPoint(
        input.airGround.fallLineAzimuthRad, -FiniteOr(input.airGround.pullupAnticipationCueDepressionRad, 0.0f));
    frame.pullupAnticipationCueVisible = frame.ccipVisible && input.airGround.pullupAnticipationCueValid;
    frame.pullupAnticipationCuePosition = pullupCue.position;
    frame.pullupAnticipationCueLimited = frame.pullupAnticipationCueVisible && !pullupCue.insideFov;
    frame.slantRangeFeet = std::max(FiniteOr(input.airGround.slantRangeMeters, 0.0f), 0.0f) * kMetersToFeet;
    frame.timeToReleaseSeconds = std::max(FiniteOr(input.airGround.timeToReleaseSeconds, 0.0f), 0.0f);
    frame.timeToGoSeconds = std::max(FiniteOr(input.airGround.timeToGoSeconds, 0.0f), 0.0f);
    frame.bombFallLineStart = attitude.fpmPosition;
    frame.bombFallLineEnd = frame.ccipPipperPosition;
    TrimSegment(frame.bombFallLineStart, frame.bombFallLineEnd, detail::kFpmRadius, detail::kCcipPipperRadius);
    BuildReleasePointFrame(input, attitude, frame);
    return frame;
}

HudApproachFrame BuildApproachFrame(const HudInputSample& input, const HudAttitudeFrame& attitude) noexcept
{
    HudApproachFrame frame;
    frame.landingVisible =
        input.approach.landingModeActive ||
        input.approach.landingGearDown ||
        input.weapon.masterMode == HudMasterMode::Landing;
    frame.forceCalibratedAirspeed = input.approach.landingGearDown;
    frame.fineAltitudeScale = frame.landingVisible;
    frame.minusTwoPointFivePitchLineVisible = frame.landingVisible;
    frame.minusTwoPointFivePitchLinePosition =
        AddHudVectors(
            attitude.ladderPosition,
            RotateHudVector(ProjectPitchOffsetToHud(-2.5f), attitude.ladderRotationDegrees));
    frame.declutterActive =
        frame.landingVisible &&
        input.approach.landingDeclutterActive &&
        !input.approach.weightOnWheels;
    frame.rollIndicatorVisible = !frame.declutterActive;
    // The lower part of the glass is needed by the approach and delivery cues.
    frame.headingTapeShiftedUp =
        frame.landingVisible || input.weapon.masterMode == HudMasterMode::AirToGround;
    frame.angleOfAttackBracketVisible = input.approach.landingGearDown && !frame.declutterActive;
    frame.angleOfAttackBracketPosition = HudVec2 {
        attitude.fpmPosition.x - kBracketLateralOffset,
        ProjectPitchOffsetToHud(-kBracketMiddleDepressionDegrees).y};
    return frame;
}

HudIlsFrame BuildIlsFrame(const HudInputSample& input,
                          const HudApproachFrame& approach,
                          const HudAttitudeFrame& attitude) noexcept
{
    HudIlsFrame frame;
    const bool ilsAvailable =
        input.ils.powered &&
        input.ils.selected &&
        input.ils.signalValid;
    frame.barsVisible = ilsAvailable && !approach.declutterActive;
    frame.localizerDeviationDots = Clamp(FiniteOr(input.ils.localizerDeviationDots, 0.0f), -2.5f, 2.5f);
    frame.glideslopeDeviationDots = Clamp(FiniteOr(input.ils.glideslopeDeviationDots, 0.0f), -2.5f, 2.5f);
    // The bars are flown onto the flight path marker: zero deviation is there.
    frame.localizerBarPosition = AddHudVectors(
        attitude.fpmPosition,
        HudVec2 {frame.localizerDeviationDots * kIlsUnitsPerDot, 0.0f});
    frame.glideslopeBarPosition = AddHudVectors(
        attitude.fpmPosition,
        HudVec2 {0.0f, frame.glideslopeDeviationDots * kIlsUnitsPerDot});
    frame.commandSteeringVisible =
        ilsAvailable &&
        input.ils.commandSteeringActive &&
        !approach.declutterActive &&
        input.approach.flightPathMarkerAvailable;
    frame.commandSteeringPosition = AddHudVectors(
        attitude.fpmPosition,
        HudVec2 {
            Clamp(frame.localizerDeviationDots * kIlsCommandUnitsPerDot, -0.22f, 0.22f),
            Clamp(frame.glideslopeDeviationDots * kIlsCommandUnitsPerDot, -0.22f, 0.22f)});
    frame.wSteeringVisible =
        ilsAvailable &&
        !approach.declutterActive &&
        !input.approach.flightPathMarkerAvailable;
    const HudVec2 gunBoreCrossPosition = detail::GunBoreCrossHudPosition();
    frame.wSteeringPosition = HudVec2 {
        gunBoreCrossPosition.x,
        gunBoreCrossPosition.y - 11.0f * detail::kHudSymbolUnitsPerMil};
    return frame;
}

HudNavigationFrame BuildNavigationFrame(const HudInputSample& input, const HudFrame& hud) noexcept
{
    HudNavigationFrame frame;
    const NavigationInputSample& navigation = input.navigation;
    const bool steerpointMode = input.weapon.masterMode != HudMasterMode::AirToAir;
    const ProjectedHudPoint steerpoint = ProjectConformalPoint(navigation.azimuthRad, navigation.elevationRad);
    // The diamond gives way to the target box when both mark the same point.
    const bool underTargetBox = hud.airGround.ccrpTargetVisible &&
        HudVectorLength(SubtractHudVectors(steerpoint.position, hud.airGround.ccrpTargetPosition)) <
            kCoincidentSymbolDistance;
    frame.steerpointVisible = navigation.steerpointValid && steerpointMode && !underTargetBox;
    frame.steerpointPosition = steerpoint.position;
    frame.steerpointLimited = frame.steerpointVisible && !steerpoint.insideFov;

    // The impact-point line, the release steering line and the ILS bars already
    // steer the flight path marker: the great-circle cue would hide them.
    const bool otherSteeringShown =
        hud.airGround.ccipVisible || hud.airGround.ccrpVisible || hud.ils.barsVisible;
    frame.greatCircleCueVisible = navigation.steerpointValid && steerpointMode && !otherSteeringShown;
    const float bearingDegrees =
        NormalizeDegrees180(FiniteOr(navigation.relativeBearingRad, 0.0f) * kRadiansToDegrees);
    const float lateralOffset = Clamp(
        bearingDegrees * kHudUnitsPerHorizontalDegree,
        -kMaximumGreatCircleOffset,
        kMaximumGreatCircleOffset);
    frame.greatCircleCuePosition = AddHudVectors(
        hud.attitude.fpmPosition,
        RotateHudVector(HudVec2 {lateralOffset, 0.0f}, hud.attitude.ladderRotationDegrees));
    frame.greatCircleCueRotationDegrees = -bearingDegrees;
    return frame;
}
} // namespace

HudAngularProjection HudConformalProjection() noexcept
{
    return HudAngularProjection {
        kHudConformalHorizontalFovDeg,
        kHudConformalVerticalFovDeg,
        kHudConformalHalfWidthUnits,
        kHudConformalHalfHeightUnits};
}

float HudPitchLadderVerticalFovDegrees() noexcept
{
    return kHudPitchLadderVerticalFovDeg;
}

ProjectedHudPoint ProjectBoresightAngularOffsetToHud(const float azimuthRad, const float elevationRad) noexcept
{
    return ProjectConformalPoint(azimuthRad, elevationRad);
}

HudVec2 ProjectPitchOffsetToHud(const float pitchOffsetDeg) noexcept
{
    return HudVec2 {0.0f, FiniteOr(pitchOffsetDeg, 0.0f) * kPitchToHudUnits};
}

bool IsInsideHudFov(const float azimuthRad, const float elevationRad) noexcept
{
    return ProjectConformalPoint(azimuthRad, elevationRad).insideFov;
}

AircraftState BuildAircraftStateForHud(const AircraftInputSample& aircraft) noexcept
{
    AircraftState state;
    const float trueSpeedMps = TrueSpeedMetersPerSecond(aircraft);
    state.elapsedSeconds = FiniteOr(aircraft.elapsedSeconds, 0.0f);
    state.pitchDegrees = NormalizeDegrees180(FiniteOr(aircraft.pitchRad, 0.0f) * kRadiansToDegrees);
    state.rollDegrees = NormalizeDegrees180(FiniteOr(aircraft.rollRad, 0.0f) * kRadiansToDegrees);
    state.headingDegrees = WrapDegrees360(FiniteOr(aircraft.headingRad, 0.0f) * kRadiansToDegrees);
    state.flightPathAngleDegrees = FlightPathSlopeRadians(aircraft) * kRadiansToDegrees;
    state.speedKts = std::max(trueSpeedMps, 0.0f) * kMetersPerSecondToKnots;
    const float inputMach = FiniteOr(aircraft.mach, 0.0f);
    state.mach = inputMach > 0.01f ? inputMach : trueSpeedMps / kSeaLevelMachMetersPerSecond;
    state.altitudeFeet = std::max(FiniteOr(aircraft.altitudeMeters, 0.0f), 0.0f) * kMetersToFeet;
    state.radarAltitudeFeet = std::max(FiniteOr(aircraft.radioAltitudeMeters, 0.0f), 0.0f) * kMetersToFeet;
    state.verticalSpeedFpm = -FiniteOr(aircraft.downSpeedMps, 0.0f) * kMetersPerSecondToFeetPerMinute;
    state.normalLoadG = FiniteOr(aircraft.normalLoadFactor, 1.0f);
    state.throttle = Clamp(FiniteOr(aircraft.throttleRatio, 0.0f), 0.0f, 1.0f);
    state.energyRate = FiniteOr(aircraft.specificEnergyRateMps, 0.0f) / 12.0f;
    state.afterburnerActive = aircraft.afterburnerActive;
    return state;
}

TargetState BuildTargetStateForHud(const TargetInputSample& target) noexcept
{
    TargetState state;
    state.valid = target.valid;
    state.rangeNm = std::max(FiniteOr(target.rangeMeters, 0.0f), 0.0f) * kMetersToNauticalMiles;
    state.closureKts = FiniteOr(target.closingSpeedMps, 0.0f) * kMetersPerSecondToKnots;
    state.aspectDegrees = WrapDegrees360(FiniteOr(target.aspectRad, 0.0f) * kRadiansToDegrees);
    state.azimuthDegrees = FiniteOr(target.azimuthRad, 0.0f) * kRadiansToDegrees;
    state.elevationDegrees = FiniteOr(target.elevationRad, 0.0f) * kRadiansToDegrees;
    state.altitudeFeet = std::max(FiniteOr(target.altitudeMeters, 0.0f), 0.0f) * kMetersToFeet;
    return state;
}

HudFrame BuildHudFrame(const HudInputSample& input) noexcept
{
    HudFrame frame;
    frame.attitude = ResolveHudAttitude(input.aircraft);
    frame.approach = BuildApproachFrame(input, frame.attitude);
    frame.airData = BuildAirDataFrame(input.aircraft, frame.attitude, frame.approach.fineAltitudeScale);
    frame.weapon = BuildWeaponFrame(input);
    frame.gun = BuildGunFrame(input);
    frame.airGround = BuildAirGroundFrame(input, frame.attitude);
    frame.ils = BuildIlsFrame(input, frame.approach, frame.attitude);
    frame.navigation = BuildNavigationFrame(input, frame);
    return frame;
}

std::string FormatHeading(const float headingDegrees)
{
    char buffer[16] {};
    std::snprintf(buffer, sizeof(buffer), "%03d", static_cast<int>(std::lround(WrapDegrees360(headingDegrees))) % 360);
    return buffer;
}

const char* MissilePhaseMnemonic(const MissileFlightPhase phase) noexcept
{
    switch (phase)
    {
    case MissileFlightPhase::Boost:
        return "BST";
    case MissileFlightPhase::Midcourse:
        return "MID";
    case MissileFlightPhase::Active:
        return "ACT";
    case MissileFlightPhase::Terminal:
        return "TERM";
    case MissileFlightPhase::Impact:
        return "HIT";
    }

    return "UNK";
}
} // namespace hud
