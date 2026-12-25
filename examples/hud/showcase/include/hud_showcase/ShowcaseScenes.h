/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief Named, reproducible HUD scenes published by the showcase tool.
 */

#include <chrono>
#include <string>
#include <vector>

#include "hud_main/HudSimulation.h"

namespace hud_showcase
{
/**
 * @brief One reproducible HUD scene, expressed as operator-panel settings.
 *
 * A scene holds no HUD coordinate: it only presets the controls of the
 * bundled mini-simulation, the ones the `hud_client` panel writes. A panel stick
 * has a dead zone, so commands below ten percent are out of its reach.
 */
struct ShowcaseScene
{
    /** Command-line name of the scene. */
    std::string name {};
    /** One-line description printed by `--list`. */
    std::string description {};
    /** Panel settings applied to the bundled mini-simulation. */
    hud_main::SimulationControls controls {};
    /** Simulated time, in seconds, at which the documentation capture is taken. */
    float captureSeconds = 0.0f;
};

/**
 * @brief Returns every showcase scene in documentation order.
 * @return Scenes with unique, non-empty names.
 */
std::vector<ShowcaseScene> BuildShowcaseScenes();

/**
 * @brief Looks a scene up by its command-line name.
 * @param scenes Scenes returned by `BuildShowcaseScenes()`.
 * @param name Case-sensitive scene name.
 * @return Matching scene, or `nullptr` when the name is unknown.
 */
const ShowcaseScene* FindShowcaseScene(const std::vector<ShowcaseScene>& scenes, const std::string& name) noexcept;

/**
 * @brief Steps the mini-simulation from its reset state up to a simulated time.
 * @param simulation Simulation reset and advanced in place.
 * @param controls Scene controls held during the whole run.
 * @param seconds Simulated duration, clamped to [0, 600] seconds; non-finite values count as zero.
 */
void AdvanceSimulationTo(hud_main::HudSimulation& simulation,
                         const hud_main::SimulationControls& controls,
                         float seconds);

/**
 * @brief Computes the next publication deadline without replaying a long pause.
 * @param previousDeadline Deadline of the tick that has just been published.
 * @param now Current time.
 * @param tickDuration Duration of one simulation tick; must be positive.
 * @return One tick after `previousDeadline`, or `now` when that deadline is
 * more than `hud_main::kMaximumSimulationTicksPerFrame` ticks in the past.
 */
std::chrono::steady_clock::time_point NextTickDeadline(
    std::chrono::steady_clock::time_point previousDeadline,
    std::chrono::steady_clock::time_point now,
    std::chrono::steady_clock::duration tickDuration) noexcept;
} // namespace hud_showcase
