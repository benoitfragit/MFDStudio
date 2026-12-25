/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#include "hud_showcase/ShowcaseScenes.h"

#include <limits>
#include <set>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace
{
hud::HudFrame CaptureFrame(const std::vector<hud_showcase::ShowcaseScene>& scenes, const std::string& name)
{
    const hud_showcase::ShowcaseScene* scene = hud_showcase::FindShowcaseScene(scenes, name);
    EXPECT_NE(scene, nullptr) << name;
    if (scene == nullptr)
    {
        return {};
    }

    hud_main::HudSimulation simulation;
    hud_showcase::AdvanceSimulationTo(simulation, scene->controls, scene->captureSeconds);
    return simulation.BuildHudFrame();
}

TEST(HudShowcaseTests, SceneNamesAreUniqueAndResolvable)
{
    const std::vector<hud_showcase::ShowcaseScene> scenes = hud_showcase::BuildShowcaseScenes();
    std::set<std::string> names;
    for (const hud_showcase::ShowcaseScene& scene : scenes)
    {
        EXPECT_FALSE(scene.name.empty());
        EXPECT_FALSE(scene.description.empty());
        EXPECT_TRUE(names.insert(scene.name).second) << scene.name;
        EXPECT_EQ(hud_showcase::FindShowcaseScene(scenes, scene.name), &scene);
    }
    EXPECT_EQ(hud_showcase::FindShowcaseScene(scenes, "unknown"), nullptr);
}

TEST(HudShowcaseTests, EachSceneShowsThePresentationItDocuments)
{
    const std::vector<hud_showcase::ShowcaseScene> scenes = hud_showcase::BuildShowcaseScenes();
    EXPECT_TRUE(CaptureFrame(scenes, "nav").navigation.steerpointVisible);
    EXPECT_GT(CaptureFrame(scenes, "turn").attitude.displayRollDegrees, 20.0f);
    EXPECT_TRUE(CaptureFrame(scenes, "landing").ils.barsVisible);
    EXPECT_TRUE(CaptureFrame(scenes, "missile").weapon.dynamicLaunchZoneVisible);
    EXPECT_TRUE(CaptureFrame(scenes, "eegs").gun.eegsFunnelVisible);
    EXPECT_TRUE(CaptureFrame(scenes, "ccip").airGround.ccipVisible);
    EXPECT_TRUE(CaptureFrame(scenes, "strafe").gun.strafeVisible);
}

TEST(HudShowcaseTests, AdvanceIsDeterministicAndRejectsNonFiniteDurations)
{
    const hud_main::SimulationControls controls;
    hud_main::HudSimulation first;
    hud_main::HudSimulation second;
    hud_showcase::AdvanceSimulationTo(first, controls, 1.5f);
    second.Step();
    hud_showcase::AdvanceSimulationTo(second, controls, 1.5f);
    EXPECT_FLOAT_EQ(first.Inputs().aircraft.altitudeMeters, second.Inputs().aircraft.altitudeMeters);
    EXPECT_NEAR(first.Inputs().aircraft.elapsedSeconds, 1.5f, 1.0e-4f);

    hud_showcase::AdvanceSimulationTo(first, controls, std::numeric_limits<float>::quiet_NaN());
    EXPECT_FLOAT_EQ(first.Inputs().aircraft.elapsedSeconds, 0.0f);
}
} // namespace
