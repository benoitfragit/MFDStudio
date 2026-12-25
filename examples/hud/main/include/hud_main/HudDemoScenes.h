/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief Frozen showcase samples of the HUD client, used to reproduce the documentation captures.
 *
 * Each scene is a deterministic, self-contained `hud::HudInputSample` with zero
 * wind and an ISA atmosphere: velocity, Mach, angle of attack, load factor,
 * line-of-sight angles, closure and ILS deviations are derived from one another.
 * The gear-down approach uses a fixed angle of attack, and the gun scenes are a
 * momentary 3 g turn, not a steady one. Nothing here belongs to the reusable
 * `hud_runtime` contract.
 */

#include <array>

#include "hud/HudTypes.h"

namespace hud_main
{
/** @brief Showcase situations selectable in the HUD client. */
enum class HudDemoScene
{
    Navigation,
    BankedTurn,
    MissileAttack,
    TargetOutsideFov,
    GunFunnel,
    GunLocked,
    Ccip,
    Strafe,
    IlsApproach,
    IlsNoSignal
};

/** @brief Every showcase scene, in panel order. */
inline constexpr std::array<HudDemoScene, 10U> kHudDemoScenes {
    HudDemoScene::Navigation,
    HudDemoScene::BankedTurn,
    HudDemoScene::MissileAttack,
    HudDemoScene::TargetOutsideFov,
    HudDemoScene::GunFunnel,
    HudDemoScene::GunLocked,
    HudDemoScene::Ccip,
    HudDemoScene::Strafe,
    HudDemoScene::IlsApproach,
    HudDemoScene::IlsNoSignal};

/**
 * @brief Returns the operator-facing label of a scene.
 * @param scene Showcase scene.
 * @return Unique static label.
 */
const char* HudDemoSceneLabel(HudDemoScene scene) noexcept;

/**
 * @brief Builds the frozen HUD input sample of a scene.
 * @param scene Showcase scene.
 * @return Complete deterministic SI sample.
 */
hud::HudInputSample BuildHudDemoScene(HudDemoScene scene);
} // namespace hud_main
