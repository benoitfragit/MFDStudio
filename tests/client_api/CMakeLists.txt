# This file is part of MFDStudio.
# Project author: Benoit Fra
# Repository: https://github.com/benoitfragit/MFDStudio
include(GoogleTest)

set(CLIENT_API_GENERATED_UI_FIXTURE_DIR
    ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/generated_ui)

set(CLIENT_API_GENERATED_UI_FIXTURE_OUTPUT_DIR
    ${CMAKE_CURRENT_BINARY_DIR}/generated_fixture)

set(CLIENT_API_GENERATED_UI_FIXTURE_HEADER
    ${CLIENT_API_GENERATED_UI_FIXTURE_OUTPUT_DIR}/GeneratedUiFixture.h)

set(CLIENT_API_GENERATED_UI_FIXTURE_SOURCE
    ${CLIENT_API_GENERATED_UI_FIXTURE_OUTPUT_DIR}/GeneratedUiFixture.cpp)

set(CLIENT_API_GENERATED_UI_FIXTURE_MAP
    ${CLIENT_API_GENERATED_UI_FIXTURE_OUTPUT_DIR}/GeneratedUiFixture.generated.map)

client_api_generate_ui(
    WINDOW_JSON "${CLIENT_API_GENERATED_UI_FIXTURE_DIR}/window.json"
    OUTPUT_HEADER "${CLIENT_API_GENERATED_UI_FIXTURE_HEADER}"
    OUTPUT_SOURCE "${CLIENT_API_GENERATED_UI_FIXTURE_SOURCE}"
    OUTPUT_MAP "${CLIENT_API_GENERATED_UI_FIXTURE_MAP}"
    NAMESPACE "generated_ui_fixture"
    UI_CLASS_NAME "GeneratedUiFixture"
    HEADER_INCLUDE "GeneratedUiFixture.h")

set(CLIENT_API_TEST_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/ExternalStreamHandleTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/AnimationTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/GeneratedUiCompiledApiTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/GeneratedUiRuntimeTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/LatestBatchPublisherTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/WindowLivenessMonitorTests.cpp
    ${CLIENT_API_GENERATED_UI_FIXTURE_SOURCE})

add_executable(client_api_tests ${CLIENT_API_TEST_SOURCES})

mfd_configure_test_runtime_output(client_api_tests)

target_include_directories(client_api_tests
    PRIVATE
        ${CLIENT_API_GENERATED_UI_FIXTURE_OUTPUT_DIR})

target_link_libraries(client_api_tests
    PRIVATE
        mfd::client)

# The publisher tests apply delivered batches to a real SceneRegistry, whose header includes the
# header-only EnTT. As a system include, its own warnings stay out of this target's warning set.
target_include_directories(client_api_tests
    SYSTEM PRIVATE
        $<TARGET_PROPERTY:EnTT::EnTT,INTERFACE_INCLUDE_DIRECTORIES>)

mfd_private_library(client_api_tests GTest::gtest_main)

target_compile_features(client_api_tests PRIVATE cxx_std_17)

mfd_enable_target_warnings(client_api_tests)

set_target_properties(client_api_tests PROPERTIES
    VS_DEBUGGER_WORKING_DIRECTORY "$<TARGET_FILE_DIR:client_api_tests>")

if(WIN32)
    add_custom_command(
        TARGET client_api_tests
        POST_BUILD
        COMMAND
            ${CMAKE_COMMAND}
            "-DDEST_DIR=$<TARGET_FILE_DIR:client_api_tests>"
            "-DRUNTIME_DLLS=$<JOIN:$<TARGET_RUNTIME_DLLS:client_api_tests>,$<SEMICOLON>>"
            -P
            "${MFD_ROOT_DIR}/cmake/CopyRuntimeDependencies.cmake"
        VERBATIM)
endif()

mfd_stage_runtime(client_api_tests WITH_RUNTIME_DLLS STAGE_SUBDIR tests)

gtest_discover_tests(client_api_tests
    WORKING_DIRECTORY "$<TARGET_FILE_DIR:client_api_tests>"
    PROPERTIES TIMEOUT 30
    DISCOVERY_TIMEOUT 60)

# The identity analysis of the publisher is internal to mfd_client_api. This target compiles it with
# its operation counters (MFD_CLIENT_COUNT_IDENTITY_OPERATIONS) and checks it against the pairwise
# reference; it does not link the library, so the program holds one definition of it.
add_executable(client_api_identity_tests
    ${CMAKE_CURRENT_SOURCE_DIR}/DynamicTargetIdentityTests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/DynamicTargetGroupingReference.cpp
    ${MFD_ROOT_DIR}/mfd_client_api/src/DynamicTargetIdentity.cpp)
mfd_configure_test_runtime_output(client_api_identity_tests)
target_include_directories(client_api_identity_tests
    PRIVATE
        ${MFD_ROOT_DIR}/mfd_client_api/src
        ${MFD_COMMON_API_PUBLIC_INCLUDE_DIR})
target_compile_definitions(client_api_identity_tests PRIVATE MFD_CLIENT_COUNT_IDENTITY_OPERATIONS)
mfd_private_library(client_api_identity_tests GTest::gtest_main)
target_compile_features(client_api_identity_tests PRIVATE cxx_std_17)
mfd_enable_target_warnings(client_api_identity_tests)
if(WIN32)
    add_custom_command(
        TARGET client_api_identity_tests
        POST_BUILD
        COMMAND
            ${CMAKE_COMMAND}
            "-DDEST_DIR=$<TARGET_FILE_DIR:client_api_identity_tests>"
            "-DRUNTIME_DLLS=$<JOIN:$<TARGET_RUNTIME_DLLS:client_api_identity_tests>,$<SEMICOLON>>"
            -P
            "${MFD_ROOT_DIR}/cmake/CopyRuntimeDependencies.cmake"
        VERBATIM)
endif()
gtest_discover_tests(client_api_identity_tests
    WORKING_DIRECTORY "$<TARGET_FILE_DIR:client_api_identity_tests>"
    PROPERTIES TIMEOUT 30
    DISCOVERY_TIMEOUT 60)

# Measurement of the identity grouping against the pairwise reference (handbook, "Generated API"). It
# prints figures and is not a behaviour test: the `local` label keeps it out of the `*-ci` presets.
# Built without the operation counters, as the library is; build in Release to compare.
add_executable(client_api_identity_benchmark
    ${CMAKE_CURRENT_SOURCE_DIR}/DynamicTargetIdentityBenchmark.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/DynamicTargetGroupingReference.cpp
    ${MFD_ROOT_DIR}/mfd_client_api/src/DynamicTargetIdentity.cpp)
target_include_directories(client_api_identity_benchmark
    PRIVATE
        ${MFD_ROOT_DIR}/mfd_client_api/src
        ${MFD_COMMON_API_PUBLIC_INCLUDE_DIR})
target_compile_features(client_api_identity_benchmark PRIVATE cxx_std_17)
mfd_enable_target_warnings(client_api_identity_benchmark)
add_test(NAME ClientApiIdentityBenchmark COMMAND client_api_identity_benchmark)
set_tests_properties(ClientApiIdentityBenchmark PROPERTIES LABELS "benchmark;local" TIMEOUT 600 RUN_SERIAL TRUE)

# Measurement of one publisher submission while the worker is busy (handbook, "Generated API"),
# same convention as the identity benchmark.
add_executable(client_api_publisher_benchmark
    ${CMAKE_CURRENT_SOURCE_DIR}/LatestBatchPublisherBenchmark.cpp)
mfd_configure_test_runtime_output(client_api_publisher_benchmark)
target_link_libraries(client_api_publisher_benchmark PRIVATE mfd::client)
target_compile_features(client_api_publisher_benchmark PRIVATE cxx_std_17)
mfd_enable_target_warnings(client_api_publisher_benchmark)
if(WIN32)
    add_custom_command(
        TARGET client_api_publisher_benchmark
        POST_BUILD
        COMMAND
            ${CMAKE_COMMAND}
            "-DDEST_DIR=$<TARGET_FILE_DIR:client_api_publisher_benchmark>"
            "-DRUNTIME_DLLS=$<JOIN:$<TARGET_RUNTIME_DLLS:client_api_publisher_benchmark>,$<SEMICOLON>>"
            -P
            "${MFD_ROOT_DIR}/cmake/CopyRuntimeDependencies.cmake"
        VERBATIM)
endif()
add_test(NAME ClientApiPublisherBenchmark COMMAND client_api_publisher_benchmark)
set_tests_properties(ClientApiPublisherBenchmark PROPERTIES LABELS "benchmark;local" TIMEOUT 600 RUN_SERIAL TRUE)

add_custom_target(client_api_tests_run
    COMMAND $<TARGET_FILE:client_api_tests>
    DEPENDS client_api_tests
    USES_TERMINAL)
