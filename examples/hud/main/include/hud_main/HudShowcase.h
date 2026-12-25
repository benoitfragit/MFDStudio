/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief Repeatable demonstration scenes of the HUD client, one per HUD mode.
 */

#include <array>

#include "hud/HudTypes.h"

namespace hud_main
{
/**
 * @brief Demonstration scenes shown by the HUD client and by the documentation.
 */
enum class ShowcaseScene
{
    /** Climbing right turn toward a steerpoint. */
    Navigation,
    /** Radar-guided missile engagement inside the launch zone. */
    RadarMissile,
    /** Infrared missile engagement at short range. */
    InfraredMissile,
    /** EEGS funnel without radar lock. */
    GunUnlocked,
    /** EEGS with radar lock and trigger held. */
    GunLocked,
    /** Dive bombing with a continuously computed impact point. */
    Ccip,
    /** Level delivery with a continuously computed release point. */
    Ccrp,
    /** Low-angle strafe pass. */
    Strafe,
    /** ILS approach with gear down and command steering. */
    IlsApproach
};

/** Every showcase scene in presentation order. */
constexpr std::array<ShowcaseScene, 9> kShowcaseScenes {
    ShowcaseScene::Navigation,
    ShowcaseScene::RadarMissile,
    ShowcaseScene::InfraredMissile,
    ShowcaseScene::GunUnlocked,
    ShowcaseScene::GunLocked,
    ShowcaseScene::Ccip,
    ShowcaseScene::Ccrp,
    ShowcaseScene::Strafe,
    ShowcaseScene::IlsApproach};

/** Duration of one scene loop in seconds; the motion returns to its start value. */
constexpr float kShowcaseLoopSeconds = 12.0f;

/**
 * @brief Returns the operator-facing name of one showcase scene.
 * @param scene Demonstration scene.
 * @return Stable label used by the control panel and by the documentation.
 */
const char* ShowcaseSceneLabel(ShowcaseScene scene) noexcept;

/**
 * @brief Builds the complete semantic HUD sample of one demonstration scene.
 * @param scene Demonstration scene.
 * @param elapsedSeconds Time since the scene started. Zero gives the still image
 * of the documentation; non-finite or negative values are treated as zero.
 * @return Complete `hud::HudInputSample`, identical for identical arguments.
 * @note The scenes are scripted facts for demonstration. They bypass the
 * mini-simulation and its armament model, never the HUD runtime.
 */
hud::HudInputSample BuildShowcaseSample(ShowcaseScene scene, float elapsedSeconds);
} // namespace hud_main
