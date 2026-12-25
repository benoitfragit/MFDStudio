# This file is part of MFDStudio.
# Project author: Benoit Fra
# Repository: https://github.com/benoitfragit/MFDStudio
#
# Headless publisher of the documented HUD scenes. It drives the bundled
# mini-simulation with fixed panel presets and links neither ImGui nor DX11.
set(MFD_HUD_MAIN_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../main")

add_executable(hud_showcase
    ${CMAKE_CURRENT_SOURCE_DIR}/include/hud_showcase/ShowcaseScenes.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/ShowcaseScenes.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp
    ${MFD_HUD_MAIN_DIR}/src/GunProjectileSimulation.cpp
    ${MFD_HUD_MAIN_DIR}/src/HudAircraftDynamics.cpp
    ${MFD_HUD_MAIN_DIR}/src/HudPhysics.cpp
    ${MFD_HUD_MAIN_DIR}/src/HudSimulation.cpp)

target_include_directories(hud_showcase
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${MFD_HUD_MAIN_DIR}/include)

target_link_libraries(hud_showcase PRIVATE hud_runtime)

target_compile_features(hud_showcase PRIVATE cxx_std_17)

mfd_enable_target_warnings(hud_showcase)

mfd_stage_hud_runtime_assets(hud_showcase)

if(WIN32)
    add_custom_command(
        TARGET hud_showcase
        POST_BUILD
        COMMAND
            ${CMAKE_COMMAND}
            "-DDEST_DIR=$<TARGET_FILE_DIR:hud_showcase>"
            "-DRUNTIME_DLLS=$<JOIN:$<TARGET_RUNTIME_DLLS:hud_showcase>,$<SEMICOLON>>"
            -P
            "${MFD_ROOT_DIR}/cmake/CopyRuntimeDependencies.cmake"
        VERBATIM)
endif()

if(MFD_BUILD_TESTS)
    mfd_add_runtime_layout_smoke_test(
        hud_showcase
        VERIFY_ASSETS
        ASSET_SOURCE_DIR "${MFD_HUD_RUNTIME_ASSET_DIR}"
        EXTRA_FILES
            assets/fonts/ShareTechMono-Regular.ttf
            assets/windows/hud_window.json
        LABELS examples)
endif()
