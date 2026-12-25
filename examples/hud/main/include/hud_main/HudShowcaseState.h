/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief Panel-independent state of the frozen showcase scene of the HUD client.
 */

#include <optional>

#include "hud/HudTypes.h"
#include "hud_main/HudDemoScenes.h"

namespace hud_main
{
/**
 * @brief Owns the frozen scene, if any, and the client decisions that depend on it.
 */
class HudShowcaseState
{
public:
    /**
     * @brief Freezes on a scene and builds its sample once.
     * @param scene Scene to show.
     */
    void Select(HudDemoScene scene);

    /**
     * @brief Returns to the live simulation.
     * @return `true` when a scene was actually left.
     */
    bool Leave() noexcept;

    /**
     * @brief Applies the RUN/PAUSE button: a frozen scene is left and the simulation runs.
     * @param running Operator run flag, updated in place.
     */
    void ToggleRun(bool& running) noexcept;

    /** @brief Tells whether a scene is frozen. @return `true` while a scene is shown. */
    bool IsFrozen() const noexcept;

    /** @brief Returns the frozen scene. @return Empty while the simulation drives the HUD. */
    std::optional<HudDemoScene> Scene() const noexcept;

    /**
     * @brief Returns the sample of the frozen scene.
     * @return Scene sample; a neutral sample before the first selection.
     */
    const hud::HudInputSample& Inputs() const noexcept;

    /**
     * @brief Tells whether the simulation clock may advance.
     * @param running Operator run flag.
     * @return `true` when running and no scene is frozen.
     */
    bool SimulationAdvances(bool running) const noexcept;

    /** @brief Tells whether a missile launch may be attempted. @return `false` while frozen. */
    bool CanFire() const noexcept;

private:
    std::optional<HudDemoScene> scene_ {};
    hud::HudInputSample inputs_ {};
};
} // namespace hud_main
