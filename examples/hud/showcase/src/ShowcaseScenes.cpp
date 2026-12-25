/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief Scene presets of the HUD showcase tool.
 */

#include "hud_showcase/ShowcaseScenes.h"

#include <algorithm>
#include <cmath>

#include "hud_main/HudSimulationTime.h"

namespace hud_showcase
{
namespace
{
using hud::HudGunMode;
using hud::HudMasterMode;
using hud::HudWeaponMode;
using hud_main::SimulationControls;

constexpr float kMaximumAdvanceSeconds = 600.0f;
constexpr float kDefaultCaptureSeconds = 3.0f;

SimulationControls WeaponControls(const HudMasterMode masterMode,
                                  const HudWeaponMode weaponMode,
                                  const HudGunMode gunMode)
{
    SimulationControls controls;
    controls.pilot.masterMode = masterMode;
    controls.pilot.weaponMode = weaponMode;
    controls.pilot.gunMode = gunMode;
    return controls;
}

ShowcaseScene NavigationScene()
{
    return ShowcaseScene {"nav", "Navigation, wings level", SimulationControls {}, kDefaultCaptureSeconds};
}

ShowcaseScene BankedTurnScene()
{
    ShowcaseScene scene {"turn", "Navigation, banked climbing turn", SimulationControls {}, 2.0f};
    scene.controls.pilot.rollCommand = 0.25f;
    scene.controls.pilot.pitchCommand = 0.15f;
    return scene;
}

ShowcaseScene BankedGunScene()
{
    ShowcaseScene scene {
        "eegs-turn",
        "Air-to-air gun presentation in a turn",
        WeaponControls(HudMasterMode::AirToAir, HudWeaponMode::AirToAirGun, HudGunMode::Eegs),
        2.0f};
    scene.controls.pilot.rollCommand = 0.25f;
    scene.controls.pilot.pitchCommand = 0.3f;
    return scene;
}

ShowcaseScene LandingScene()
{
    // Idle thrust from the cruise scene settles into a slow descent. The terrain is
    // raised so that this descent ends a few hundred feet above it.
    ShowcaseScene scene {"landing", "ILS approach, gear down", SimulationControls {}, 104.0f};
    scene.controls.pilot.throttle = 0.0f;
    scene.controls.pilot.pitchCommand = 0.002f;
    scene.controls.environment.terrainElevationMeters = 4560.0f;
    scene.controls.pilot.masterMode = HudMasterMode::Landing;
    scene.controls.pilot.landingGearDown = true;
    scene.controls.pilot.landingModeActive = true;
    scene.controls.pilot.ilsPowered = true;
    scene.controls.pilot.ilsSelected = true;
    scene.controls.pilot.ilsSignalValid = true;
    scene.controls.pilot.ilsCommandSteeringActive = true;
    return scene;
}
} // namespace

std::vector<ShowcaseScene> BuildShowcaseScenes()
{
    return {
        NavigationScene(),
        BankedTurnScene(),
        LandingScene(),
        ShowcaseScene {
            "missile",
            "Air-to-air missile presentation",
            WeaponControls(HudMasterMode::AirToAir, HudWeaponMode::AirToAirMissile, HudGunMode::None),
            kDefaultCaptureSeconds},
        ShowcaseScene {
            "eegs",
            "Air-to-air gun presentation, no lock",
            WeaponControls(HudMasterMode::AirToAir, HudWeaponMode::AirToAirGun, HudGunMode::Eegs),
            kDefaultCaptureSeconds},
        BankedGunScene(),
        ShowcaseScene {
            "ccip",
            "Air-to-ground CCIP presentation",
            WeaponControls(HudMasterMode::AirToGround, HudWeaponMode::AirToGroundCcip, HudGunMode::None),
            kDefaultCaptureSeconds},
        ShowcaseScene {
            "strafe",
            "Air-to-ground strafe presentation",
            WeaponControls(HudMasterMode::AirToGround, HudWeaponMode::AirToGroundStrafe, HudGunMode::Strafe),
            kDefaultCaptureSeconds}};
}

const ShowcaseScene* FindShowcaseScene(const std::vector<ShowcaseScene>& scenes, const std::string& name) noexcept
{
    const auto scene = std::find_if(
        scenes.begin(),
        scenes.end(),
        [&name](const ShowcaseScene& candidate)
        {
            return candidate.name == name;
        });
    return scene == scenes.end() ? nullptr : &*scene;
}

void AdvanceSimulationTo(hud_main::HudSimulation& simulation,
                         const SimulationControls& controls,
                         const float seconds)
{
    const double boundedSeconds =
        std::isfinite(seconds) ? static_cast<double>(std::clamp(seconds, 0.0f, kMaximumAdvanceSeconds)) : 0.0;
    const int tickCount = static_cast<int>(std::lround(boundedSeconds / hud_main::kHudSimulationStepSeconds));
    simulation.Reset();
    simulation.SetSimulationControls(controls);
    for (int tick = 0; tick < tickCount; ++tick)
    {
        simulation.Step();
    }
}

std::chrono::steady_clock::time_point NextTickDeadline(
    const std::chrono::steady_clock::time_point previousDeadline,
    const std::chrono::steady_clock::time_point now,
    const std::chrono::steady_clock::duration tickDuration) noexcept
{
    const std::chrono::steady_clock::time_point deadline = previousDeadline + tickDuration;
    const auto maximumLag = tickDuration * static_cast<int>(hud_main::kMaximumSimulationTicksPerFrame);
    return now - deadline > maximumLag ? now : deadline;
}
} // namespace hud_showcase
