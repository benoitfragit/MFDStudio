/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief Demo producer of the FCR overlay and added-page data.
 */

#include <array>

#include "MfdTypes.h"

namespace lhld
{
/**
 * @brief Deterministic producer of datalink, threat, ground-map, pod and weapon data.
 *
 * Works in a fixed north-up frame centered on the start position. Every
 * published bearing and range is recomputed from the ownship heading, so the
 * scene rotates coherently with the HSD.
 */
class MfdAvionicsSimulation
{
public:
    /** @brief Restores the scripted scene. */
    void Reset() noexcept;

    /**
     * @brief Applies operator controls after validating their numeric values.
     * @param controls Requested controls.
     */
    void ApplyControls(const AvionicsControls& controls) noexcept;

    /** @brief Returns the validated operator controls. */
    const AvionicsControls& Controls() const noexcept;

    /**
     * @brief Advances the scripted scene.
     * @param deltaSeconds Finite, non-negative and bounded step in seconds.
     * @param ownshipSpeedKts Ground speed moving the ground map, in knots.
     */
    void Step(float deltaSeconds, float ownshipSpeedKts) noexcept;

    /**
     * @brief Publishes the scene in one sample.
     * @param sample Sample whose ownship, radar tracks and stores are up to date.
     */
    void Publish(MfdInputSample& sample) const noexcept;

private:
    void PublishDatalink(MfdInputSample& sample) const noexcept;
    void PublishGroundMap(MfdInputSample& sample) const noexcept;
    void PublishLaunchZone(MfdInputSample& sample) const noexcept;
    void PublishSensors(MfdInputSample& sample) const noexcept;

    /** @brief Validated operator controls. */
    AvionicsControls controls_ {};
    /** @brief Bounded scene clock in seconds. */
    float elapsedSeconds_ = 0.0f;
    /** @brief Distance flown over the ground map in nautical miles, held while it is frozen. */
    float groundMapDistanceNm_ = 0.0f;
    /** @brief Time since the weapon was powered, saturated at the spin-up time. */
    float weaponPoweredSeconds_ = 0.0f;
};
} // namespace lhld
