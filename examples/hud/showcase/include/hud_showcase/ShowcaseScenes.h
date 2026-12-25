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

#include <string>
#include <vector>

#include "hud_main/HudSimulation.h"

namespace hud_showcase
{
/**
 * @brief One reproducible HUD scene, expressed as operator-panel settings.
 *
 * A scene holds no HUD coordinate: it only presets the controls that the
 * `hud_client` panel exposes, so every scene can also be reached by hand.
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
} // namespace hud_showcase
