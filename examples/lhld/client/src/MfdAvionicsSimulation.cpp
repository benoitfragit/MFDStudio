/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief Implementation of the demo FCR overlay and added-page data.
 */

#include "MfdAvionicsSimulation.h"

#include <algorithm>
#include <cmath>

#include "MfdRadarControls.h"

namespace lhld
{
namespace
{
constexpr float kSceneSeconds = 600.0f;
constexpr float kSharedTrackAltitudeFt = 12000.0f;
constexpr float kGroundMapDepthNm = 40.0f;
constexpr float kWeaponSpinUpSeconds = 5.0f;
constexpr float kTimeToGoSeconds = 60.0f;
constexpr float kIffPeriodSeconds = 6.0f;
constexpr float kIffReplySeconds = 2.0f;
constexpr float kLaunchZoneMaximumRangeNm = 22.0f;
constexpr float kSecondsPerHour = 3600.0f;

struct DatalinkSeed
{
    DatalinkIdentity identity;
    float bearingDeg;
    float rangeNm;
    float headingDeg;
    float altitudeFt;
    int flightNumber;
    /** Radar track slot reported by the datalink too, or -1 for a scripted position. */
    int radarTrackSlot;
};

constexpr std::array<DatalinkSeed, 6> kDatalinkSeeds {{
    {DatalinkIdentity::Wingman, 40.0f, 13.0f, 15.0f, 21000.0f, 2, -1},
    {DatalinkIdentity::Wingman, 270.0f, 17.0f, 15.0f, 24000.0f, 3, -1},
    {DatalinkIdentity::Friendly, 335.0f, 21.0f, 80.0f, 28000.0f, 0, -1},
    {DatalinkIdentity::Unknown, 350.0f, 33.0f, 200.0f, 16000.0f, 0, -1},
    {DatalinkIdentity::Hostile, 0.0f, 0.0f, 0.0f, 0.0f, 0, 6},
    {DatalinkIdentity::Hostile, 68.0f, 66.0f, 240.0f, 26000.0f, 0, -1}}};

constexpr std::array<ThreatRing, 3> kThreatSeeds {{
    {true, 20.0f, 60.0f, 14.0f, 2},
    {true, 95.0f, 46.0f, 10.0f, 6},
    {true, 310.0f, 52.0f, 18.0f, 10}}};

constexpr std::array<GroundReturn, 14> kGroundSeeds {{
    {true, 8.0f, -22.0f},
    {true, 12.0f, 14.0f},
    {true, 13.0f, 17.0f},
    {true, 17.0f, -8.0f},
    {true, 19.0f, -5.0f},
    {true, 20.0f, 31.0f},
    {true, 22.0f, 4.0f},
    {true, 23.0f, 6.0f},
    {true, 26.0f, -28.0f},
    {true, 28.0f, -25.0f},
    {true, 31.0f, 12.0f},
    {true, 33.0f, -12.0f},
    {true, 34.0f, 22.0f},
    {true, 37.0f, -2.0f}}};

float ClampFinite(const float value, const float fallback, const float low, const float high) noexcept
{
    return std::clamp(std::isfinite(value) ? value : fallback, low, high);
}

int DesignatedTrack(const MfdInputSample& sample) noexcept
{
    for (std::size_t index = 0; index < kMaxRadarTracks; ++index)
    {
        const RadarTrack& track = sample.tracks[index];
        if (track.active &&
            (track.state == RadarTrackState::SystemTarget || track.state == RadarTrackState::SingleTargetTrack))
        {
            return static_cast<int>(index);
        }
    }
    return -1;
}
} // namespace

void MfdAvionicsSimulation::Reset() noexcept
{
    controls_ = AvionicsControls {};
    elapsedSeconds_ = 0.0f;
    groundMapSeconds_ = 0.0f;
    weaponPoweredSeconds_ = 0.0f;
}

const AvionicsControls& MfdAvionicsSimulation::Controls() const noexcept
{
    return controls_;
}

void MfdAvionicsSimulation::ApplyControls(const AvionicsControls& controls) noexcept
{
    controls_ = controls;
    controls_.groundMap.rangeScaleNm = NormalizeRadarRangeScale(controls.groundMap.rangeScaleNm);
    controls_.groundMap.cursorPosition = MfdVec2 {
        ClampFinite(controls.groundMap.cursorPosition.x, 0.0f, -1.0f, 1.0f),
        ClampFinite(controls.groundMap.cursorPosition.y, 0.0f, -1.0f, 1.0f)};
    if (!controls_.weaponVideo.powered)
    {
        weaponPoweredSeconds_ = 0.0f;
    }
}

void MfdAvionicsSimulation::Step(const float deltaSeconds) noexcept
{
    elapsedSeconds_ = std::fmod(elapsedSeconds_ + deltaSeconds, kSceneSeconds);
    if (!controls_.groundMap.frozen)
    {
        groundMapSeconds_ = std::fmod(groundMapSeconds_ + deltaSeconds, kSceneSeconds);
    }
    if (controls_.weaponVideo.powered)
    {
        weaponPoweredSeconds_ = std::min(weaponPoweredSeconds_ + deltaSeconds, kWeaponSpinUpSeconds);
    }
}

void MfdAvionicsSimulation::Publish(MfdInputSample& sample) const noexcept
{
    sample.avionics.controls = controls_;
    sample.avionics.threats = {};
    std::copy(kThreatSeeds.begin(), kThreatSeeds.end(), sample.avionics.threats.begin());
    PublishDatalink(sample);
    PublishGroundMap(sample);
    PublishLaunchZone(sample);
    PublishSensors(sample);
}

void MfdAvionicsSimulation::PublishDatalink(MfdInputSample& sample) const noexcept
{
    sample.avionics.datalink = {};
    for (std::size_t index = 0; index < kDatalinkSeeds.size(); ++index)
    {
        const DatalinkSeed& seed = kDatalinkSeeds[index];
        const float phase = elapsedSeconds_ * 0.05f + static_cast<float>(index);
        DatalinkTrack& track = sample.avionics.datalink[index];
        track.active = true;
        track.identity = seed.identity;
        track.bearingDeg = seed.bearingDeg + 2.0f * std::sin(phase);
        track.rangeNm = seed.rangeNm + std::cos(phase);
        track.headingDeg = seed.headingDeg;
        track.altitudeFt = seed.altitudeFt;
        track.flightNumber = seed.flightNumber;
        if (seed.radarTrackSlot >= 0)
        {
            const RadarTrack& radarTrack = sample.tracks[static_cast<std::size_t>(seed.radarTrackSlot)];
            track.bearingDeg = sample.ownship.headingDeg + radarTrack.azimuthDeg;
            track.rangeNm = radarTrack.rangeNm;
            track.headingDeg = radarTrack.headingDeg;
            track.altitudeFt = kSharedTrackAltitudeFt;
            track.radarCorrelated = radarTrack.active;
        }
    }
}

void MfdAvionicsSimulation::PublishGroundMap(MfdInputSample& sample) const noexcept
{
    sample.avionics.groundReturns = {};
    if (sample.radar.operatingState == RadarOperatingState::Operating)
    {
        const float closingNm = sample.ownship.speedKts * groundMapSeconds_ / kSecondsPerHour;
        for (std::size_t index = 0; index < kGroundSeeds.size(); ++index)
        {
            GroundReturn& groundReturn = sample.avionics.groundReturns[index];
            groundReturn = kGroundSeeds[index];
            // Overflown returns come back at the far edge, which keeps the map populated.
            groundReturn.rangeNm = std::fmod(kGroundSeeds[index].rangeNm + kGroundMapDepthNm -
                                                 std::fmod(closingNm, kGroundMapDepthNm),
                                             kGroundMapDepthNm);
        }
    }
}

void MfdAvionicsSimulation::PublishLaunchZone(MfdInputSample& sample) const noexcept
{
    const int designated = DesignatedTrack(sample);
    sample.avionics.launchZone = LaunchZone {};
    sample.avionics.iffReplyTrack = -1;
    if (designated < 0)
    {
        return;
    }

    const RadarTrack& track = sample.tracks[static_cast<std::size_t>(designated)];
    // A closing target extends the zone and an opening one shortens it.
    const float closureFactor = ClampFinite(1.0f + track.closureKts / 2000.0f, 1.0f, 0.5f, 1.5f);
    LaunchZone& zone = sample.avionics.launchZone;
    zone.valid = true;
    zone.minimumNm = 2.0f;
    zone.maneuverMinimumNm = 5.0f * closureFactor;
    zone.maneuverMaximumNm = 0.5f * kLaunchZoneMaximumRangeNm * closureFactor;
    zone.maximumNm = kLaunchZoneMaximumRangeNm * closureFactor;
    if (std::fmod(elapsedSeconds_, kIffPeriodSeconds) < kIffReplySeconds && !track.hostile)
    {
        sample.avionics.iffReplyTrack = designated;
    }
}

void MfdAvionicsSimulation::PublishSensors(MfdInputSample& sample) const noexcept
{
    const float closingNm = sample.ownship.speedKts * std::fmod(elapsedSeconds_, kTimeToGoSeconds) / kSecondsPerHour;
    TgpTelemetry& tgp = sample.avionics.tgp;
    tgp.slantRangeNm = std::max(1.0f, 9.0f - closingNm);
    tgp.timeToGoSeconds = kTimeToGoSeconds - std::fmod(elapsedSeconds_, kTimeToGoSeconds);
    tgp.azimuthDeg = 18.0f;
    tgp.depressionDeg = 28.0f + 0.4f * std::fmod(elapsedSeconds_, kTimeToGoSeconds);
    tgp.laserFiring = controls_.tgp.laserArmed && controls_.tgp.mode == TgpMode::AirToGround;

    WeaponVideoTelemetry& weapon = sample.avionics.weaponVideo;
    weapon.timedOut = controls_.weaponVideo.powered && weaponPoweredSeconds_ >= kWeaponSpinUpSeconds;
    weapon.seekerAngleDeg = MfdVec2 {
        14.0f * std::sin(elapsedSeconds_ * 0.3f),
        -6.0f + 3.0f * std::cos(elapsedSeconds_ * 0.2f)};
    weapon.insideLaunchLimits = std::hypot(weapon.seekerAngleDeg.x, weapon.seekerAngleDeg.y) <= 10.0f;
}
} // namespace lhld
