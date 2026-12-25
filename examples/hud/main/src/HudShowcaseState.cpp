/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief Implementation of the showcase freeze/resume decisions.
 */

#include "hud_main/HudShowcaseState.h"

namespace hud_main
{
void HudShowcaseState::Select(const HudDemoScene scene)
{
    inputs_ = BuildHudDemoScene(scene);
    scene_ = scene;
}

bool HudShowcaseState::Leave() noexcept
{
    const bool wasFrozen = scene_.has_value();
    scene_.reset();
    return wasFrozen;
}

void HudShowcaseState::ToggleRun(bool& running) noexcept
{
    running = Leave() || !running;
}

bool HudShowcaseState::IsFrozen() const noexcept
{
    return scene_.has_value();
}

std::optional<HudDemoScene> HudShowcaseState::Scene() const noexcept
{
    return scene_;
}

const hud::HudInputSample& HudShowcaseState::Inputs() const noexcept
{
    return inputs_;
}

bool HudShowcaseState::SimulationAdvances(const bool running) const noexcept
{
    return running && !scene_.has_value();
}

bool HudShowcaseState::CanFire() const noexcept
{
    return !scene_.has_value();
}
} // namespace hud_main
