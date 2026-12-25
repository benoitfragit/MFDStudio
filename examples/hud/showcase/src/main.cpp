/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief Entry point of the headless HUD showcase publisher.
 */

#include <chrono>
#include <exception>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "hud/HudRuntimeClient.h"
#include "hud_main/HudSimulationTime.h"
#include "hud_showcase/ShowcaseScenes.h"

namespace
{
struct ShowcaseOptions
{
    std::string sceneName {"nav"};
    std::string assetRoot {};
    bool animate = false;
    bool list = false;
};

void PrintUsage()
{
    std::cout << "Usage: hud_showcase [--scene NAME] [--animate] [--assets DIRECTORY] [--list]\n"
                 "Start the HUD window first. The scene stays on screen until the window closes\n"
                 "or the tool is interrupted.\n";
}

bool ParseOptions(const std::vector<std::string>& arguments, ShowcaseOptions& options)
{
    for (std::size_t index = 0U; index < arguments.size(); ++index)
    {
        const std::string& argument = arguments[index];
        const bool hasValue = index + 1U < arguments.size();
        if (argument == "--list")
        {
            options.list = true;
        }
        else if (argument == "--animate")
        {
            options.animate = true;
        }
        else if (argument == "--scene" && hasValue)
        {
            options.sceneName = arguments[++index];
        }
        else if (argument == "--assets" && hasValue)
        {
            options.assetRoot = arguments[++index];
        }
        else
        {
            return false;
        }
    }

    return true;
}

void PrintScenes(const std::vector<hud_showcase::ShowcaseScene>& scenes)
{
    for (const hud_showcase::ShowcaseScene& scene : scenes)
    {
        std::cout << scene.name << " - " << scene.description << '\n';
    }
}

int PublishScene(const hud_showcase::ShowcaseScene& scene, const ShowcaseOptions& options)
{
    hud::HudRuntimeConfig config;
    config.assetRoot = options.assetRoot;
    hud::HudRuntimeClient client;
    std::string error;
    if (!client.Initialize(config, error))
    {
        std::cerr << "Unable to initialize the HUD client: " << error << '\n';
        return 1;
    }

    hud_main::HudSimulation simulation;
    // Without --animate the simulation stops at the documented capture time, so
    // the same scene always shows the same frame.
    hud_showcase::AdvanceSimulationTo(simulation, scene.controls, options.animate ? 0.0f : scene.captureSeconds);

    const auto tickDuration = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
        std::chrono::duration<double>(hud_main::kHudSimulationStepSeconds));
    auto nextTick = std::chrono::steady_clock::now();
    while (client.Publish(simulation.Inputs(), error))
    {
        nextTick = hud_showcase::NextTickDeadline(nextTick, std::chrono::steady_clock::now(), tickDuration);
        std::this_thread::sleep_until(nextTick);
        if (options.animate)
        {
            simulation.Step();
        }
    }

    // The client reports a closed window and a lost transport the same way, so
    // the reason is printed and both end the scene with exit code 0.
    std::cout << "Showcase stopped: " << error << '\n';
    return 0;
}
} // namespace

int main(const int argumentCount, char* argumentValues[])
{
    try
    {
        ShowcaseOptions options;
        if (!ParseOptions(std::vector<std::string>(argumentValues + 1, argumentValues + argumentCount), options))
        {
            PrintUsage();
            return 2;
        }

        const std::vector<hud_showcase::ShowcaseScene> scenes = hud_showcase::BuildShowcaseScenes();
        if (options.list)
        {
            PrintScenes(scenes);
            return 0;
        }

        const hud_showcase::ShowcaseScene* scene = hud_showcase::FindShowcaseScene(scenes, options.sceneName);
        if (scene == nullptr)
        {
            std::cerr << "Unknown scene: " << options.sceneName << '\n';
            PrintScenes(scenes);
            return 2;
        }

        return PublishScene(*scene, options);
    }
    catch (const std::exception& exception)
    {
        std::cerr << "Fatal error: " << exception.what() << '\n';
        return 1;
    }
}
