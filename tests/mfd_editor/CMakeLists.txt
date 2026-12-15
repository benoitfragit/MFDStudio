# This file is part of MFDStudio.
# Project author: Benoit Fra
# Repository: https://github.com/benoitfragit/MFDStudio
include(GoogleTest)

set(MFD_EDITOR_TEST_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorInspectorEditTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorPrimitiveInspectorScopeTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorApplicationInternalTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorFocusedStudioTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorSidebarLayoutTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorAssetWatcherTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorAutosaveSchedulerTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorAssetReferenceIndexServiceTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorAssetPathServiceTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorFileCommitTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorFileCommitFailureTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorDocumentSerializerTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorDesignExportServiceTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorFullscreenPreviewControllerTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorLaunchOptionsTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorWorkspaceLayoutTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorResponsiveLayoutTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorLayerFocusControllerTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorPagePreviewDrawOrderControllerTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorPagePreviewHitTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorProblemNavigationTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorContainerTreeViewTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorSidebarFilterTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorPageManagementServiceTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorPageImportServiceTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorPageRenameServiceTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorPrimitiveClipboardServiceTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorRecentWindowsServiceTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorReticleExtractionServiceTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorReticleUsageHighlightServiceTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorReticleRenameServiceTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorSnappingTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorTutorialDataTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorColorPickerTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorExternalStreamInspectorTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorUiThemeTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorUiStatePersistenceTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorUndoHistoryTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/WidgetEditorHostTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorResizeGestureTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorViewportSnapTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorViewportGridTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorWidgetPreviewControllerTests.cpp)

add_executable(mfd_editor_tests ${MFD_EDITOR_TEST_SOURCES})

mfd_configure_test_runtime_output(mfd_editor_tests)

target_link_libraries(mfd_editor_tests
    PRIVATE
        mfd::io_json
        mfd::model
        mfd::runtime
        mfd::render_raylib)

mfd_private_library(mfd_editor_tests GTest::gtest_main)
mfd_private_library(mfd_editor_tests nlohmann_json::nlohmann_json)
mfd_private_library(mfd_editor_tests imgui)

target_include_directories(mfd_editor_tests
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${MFD_WIDGETS_ROOT_DIR}/editor/include
        ${MFD_WIDGETS_ROOT_DIR}/editor/src
        ${MFD_ROOT_DIR}/mfd_editor/include
        ${MFD_ROOT_DIR}/mfd_editor/src
        ${MFD_ROOT_DIR}/mfd_common_api/include
        ${MFD_ROOT_DIR}/mfd_api/include
        ${MFD_ROOT_DIR}/mfd_api/src/render
        ${MFD_APILEVEL1_RUNTIME_INCLUDE_DIR}
        ${MFD_WIDGETS_INCLUDE_DIR}
        ${MFD_WIDGETS_ROOT_DIR}/runtime/src)

target_sources(mfd_editor_tests
    PRIVATE
        ${MFD_WIDGETS_ROOT_DIR}/editor/src/WidgetAssetService.cpp
        ${MFD_WIDGETS_ROOT_DIR}/editor/src/WidgetEditorHost.cpp
        ${MFD_ROOT_DIR}/mfd_editor/include/EditorAssetReferenceIndexService.h
        ${MFD_ROOT_DIR}/mfd_editor/src/EditorAssetReferenceIndexService.cpp
        ${MFD_ROOT_DIR}/mfd_editor/include/EditorAssetPathService.h
        ${MFD_ROOT_DIR}/mfd_editor/src/EditorAssetPathService.cpp
        ${MFD_ROOT_DIR}/mfd_editor/include/EditorAssetWatcher.h
        ${MFD_ROOT_DIR}/mfd_editor/include/internal/EditorAssetSurveillance.h
        ${MFD_ROOT_DIR}/mfd_editor/src/EditorAssetSurveillance.cpp
        ${MFD_ROOT_DIR}/mfd_editor/src/EditorAssetWatcher.cpp
        ${MFD_ROOT_DIR}/mfd_editor/include/EditorLaunchOptions.h
        ${MFD_ROOT_DIR}/mfd_editor/src/EditorLaunchOptions.cpp
        ${MFD_ROOT_DIR}/mfd_editor/src/application/EditorColorPicker.cpp
        ${MFD_ROOT_DIR}/mfd_editor/src/application/EditorExternalStreamInspector.cpp
        ${MFD_ROOT_DIR}/mfd_editor/src/EditorTutorialData.cpp
        ${MFD_ROOT_DIR}/mfd_editor/src/EditorFileCommit.cpp
        ${MFD_ROOT_DIR}/mfd_editor/src/EditorDocumentSerializer.cpp
        ${MFD_ROOT_DIR}/mfd_editor/include/EditorDesignExportService.h
        ${MFD_ROOT_DIR}/mfd_editor/src/EditorDesignExportService.cpp
        ${MFD_ROOT_DIR}/mfd_editor/src/application/EditorContainerTreeView.cpp
        ${MFD_ROOT_DIR}/mfd_editor/src/application/EditorFocusedStudio.cpp
        ${MFD_ROOT_DIR}/mfd_editor/include/EditorFullscreenPreviewController.h
        ${MFD_ROOT_DIR}/mfd_editor/src/EditorFullscreenPreviewController.cpp
        ${MFD_ROOT_DIR}/mfd_editor/include/EditorWorkspaceLayout.h
        ${MFD_ROOT_DIR}/mfd_editor/src/EditorWorkspaceLayout.cpp
        ${MFD_ROOT_DIR}/mfd_editor/include/EditorResponsiveLayout.h
        ${MFD_ROOT_DIR}/mfd_editor/src/EditorResponsiveLayout.cpp
        ${MFD_ROOT_DIR}/mfd_editor/include/EditorLayerFocusController.h
        ${MFD_ROOT_DIR}/mfd_editor/src/EditorLayerFocusController.cpp
        ${MFD_ROOT_DIR}/mfd_editor/include/internal/application/EditorPagePreviewDrawOrderController.h
        ${MFD_ROOT_DIR}/mfd_editor/src/EditorPagePreviewDrawOrderController.cpp
        ${MFD_ROOT_DIR}/mfd_editor/include/EditorPageManagementService.h
        ${MFD_ROOT_DIR}/mfd_editor/src/EditorPageManagementService.cpp
        ${MFD_ROOT_DIR}/mfd_editor/include/EditorPageImportService.h
        ${MFD_ROOT_DIR}/mfd_editor/src/EditorPageImportService.cpp
        ${MFD_ROOT_DIR}/mfd_editor/include/EditorPageRenameService.h
        ${MFD_ROOT_DIR}/mfd_editor/src/EditorPageRenameService.cpp
        ${MFD_ROOT_DIR}/mfd_editor/include/EditorPrimitiveClipboardService.h
        ${MFD_ROOT_DIR}/mfd_editor/src/EditorPrimitiveClipboardService.cpp
        ${MFD_ROOT_DIR}/mfd_editor/include/EditorRecentWindowsService.h
        ${MFD_ROOT_DIR}/mfd_editor/src/EditorRecentWindowsService.cpp
        ${MFD_ROOT_DIR}/mfd_editor/include/EditorReticleExtractionService.h
        ${MFD_ROOT_DIR}/mfd_editor/src/EditorReticleExtractionService.cpp
        ${MFD_ROOT_DIR}/mfd_editor/include/EditorReticleRenameService.h
        ${MFD_ROOT_DIR}/mfd_editor/src/EditorReticleRenameService.cpp
        ${MFD_ROOT_DIR}/mfd_editor/include/EditorReticleUsageHighlightService.h
        ${MFD_ROOT_DIR}/mfd_editor/src/EditorReticleUsageHighlightService.cpp
        ${MFD_ROOT_DIR}/mfd_editor/include/EditorUiStatePersistence.h
        ${MFD_ROOT_DIR}/mfd_editor/src/EditorUiStatePersistence.cpp
        ${MFD_ROOT_DIR}/mfd_editor/include/internal/application/EditorViewportGrid.h
        ${MFD_ROOT_DIR}/mfd_editor/include/internal/application/EditorSidebarLayout.h
        ${MFD_ROOT_DIR}/mfd_editor/src/application/EditorSidebarLayout.cpp
        ${MFD_ROOT_DIR}/mfd_editor/src/application/EditorViewportGrid.cpp
        ${MFD_ROOT_DIR}/mfd_editor/include/internal/application/EditorResizeGesture.h
        ${MFD_ROOT_DIR}/mfd_editor/include/internal/application/EditorViewportSnap.h
        ${MFD_ROOT_DIR}/mfd_editor/src/application/EditorResizeGesture.cpp
        ${MFD_ROOT_DIR}/mfd_editor/src/application/EditorTemplateGlyphStroke.cpp
        ${MFD_ROOT_DIR}/mfd_editor/src/application/EditorPrimitiveRename.cpp
        ${MFD_ROOT_DIR}/mfd_editor/src/application/EditorViewportSnap.cpp
        ${MFD_ROOT_DIR}/mfd_editor/include/internal/application/EditorWidgetPreviewController.h
        ${MFD_ROOT_DIR}/mfd_editor/src/application/EditorWidgetPreviewController.cpp
        ${MFD_ROOT_DIR}/mfd_editor/src/EditorUiTheme.cpp)

target_compile_features(mfd_editor_tests PRIVATE cxx_std_17)

mfd_enable_target_warnings(mfd_editor_tests)

set_target_properties(mfd_editor_tests PROPERTIES
    VS_DEBUGGER_WORKING_DIRECTORY "$<TARGET_FILE_DIR:mfd_editor_tests>")

if(WIN32)
    add_dependencies(mfd_editor_tests mfd_editor_widgets_api1)
    add_custom_command(
        TARGET mfd_editor_tests
        POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:mfd_editor_widgets_api1>
            $<TARGET_FILE_DIR:mfd_editor_tests>/
        COMMAND
            ${CMAKE_COMMAND}
            "-DDEST_DIR=$<TARGET_FILE_DIR:mfd_editor_tests>"
            "-DRUNTIME_DLLS=$<JOIN:$<TARGET_RUNTIME_DLLS:mfd_editor_tests>,$<SEMICOLON>>"
            -P
            "${MFD_ROOT_DIR}/cmake/CopyRuntimeDependencies.cmake"
        VERBATIM)
endif()

mfd_stage_runtime(mfd_editor_tests WITH_RUNTIME_DLLS STAGE_SUBDIR tests)

gtest_discover_tests(mfd_editor_tests
    WORKING_DIRECTORY "$<TARGET_FILE_DIR:mfd_editor_tests>"
    DISCOVERY_TIMEOUT 60)

add_custom_target(mfd_editor_tests_run
    COMMAND $<TARGET_FILE:mfd_editor_tests>
    DEPENDS mfd_editor_tests
    USES_TERMINAL)

# Measurement of the asset surveillance on real files (editor handbook, "External change detection").
# It prints figures and is not a behaviour test: the `local` label keeps it out of the `*-ci` presets.
add_executable(mfd_editor_watcher_benchmark
    ${CMAKE_CURRENT_SOURCE_DIR}/EditorAssetWatcherBenchmark.cpp
    ${MFD_ROOT_DIR}/mfd_editor/src/EditorAssetSurveillance.cpp
    ${MFD_ROOT_DIR}/mfd_editor/src/EditorAssetWatcher.cpp)
target_include_directories(mfd_editor_watcher_benchmark
    PRIVATE
        ${MFD_ROOT_DIR}/mfd_editor/include
        ${MFD_ROOT_DIR}/mfd_api/include)
target_compile_features(mfd_editor_watcher_benchmark PRIVATE cxx_std_17)
mfd_enable_target_warnings(mfd_editor_watcher_benchmark)
add_test(NAME EditorAssetWatcherBenchmark
    COMMAND mfd_editor_watcher_benchmark "${MFD_ROOT_DIR}/examples")
set_tests_properties(EditorAssetWatcherBenchmark PROPERTIES LABELS "benchmark;local" TIMEOUT 600 RUN_SERIAL TRUE)
