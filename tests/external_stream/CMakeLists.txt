include(GoogleTest)
find_package(Python3 COMPONENTS Interpreter REQUIRED)
add_test(NAME ExternalStreamPythonPattern COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_pattern.py)
add_test(NAME ExternalStreamPythonStartup COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_producer.py)
add_executable(external_stream_tests ProtocolTests.cpp BudgetTests.cpp BudgetRecoveryTests.cpp GlErrorBoundaryTests.cpp)
target_link_libraries(external_stream_tests PRIVATE mfd::external_stream GTest::gtest_main)
target_include_directories(external_stream_tests PRIVATE "${MFD_ROOT_DIR}/mfd_external_stream/src")
target_compile_features(external_stream_tests PRIVATE cxx_std_17)
gtest_discover_tests(external_stream_tests DISCOVERY_TIMEOUT 30)
if(WIN32)
    # Only this private copy contains fault injection. Production has no test switch/API.
    get_target_property(stream_test_sources mfd_external_stream SOURCES)
    list(TRANSFORM stream_test_sources PREPEND "${MFD_ROOT_DIR}/mfd_external_stream/")
    add_library(external_stream_gpu_support STATIC ${stream_test_sources})
    target_compile_definitions(external_stream_gpu_support PRIVATE MFD_STREAM_TEST_HOOKS NOMINMAX WIN32_LEAN_AND_MEAN)
    target_compile_features(external_stream_gpu_support PRIVATE cxx_std_17)
    target_include_directories(external_stream_gpu_support PUBLIC
        "${MFD_ROOT_DIR}/mfd_external_stream/include" "${MFD_COMMON_API_PUBLIC_INCLUDE_DIR}"
        "${MFD_ROOT_DIR}/mfd_external_stream/src")
    target_link_libraries(external_stream_gpu_support PUBLIC d3d11 dxgi opengl32)
    mfd_enable_target_warnings(external_stream_gpu_support)
    add_executable(external_stream_gpu_test GpuIntegration.cpp GpuContext.cpp)
    target_link_libraries(external_stream_gpu_test PRIVATE external_stream_gpu_support raylib)
    target_compile_definitions(external_stream_gpu_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_compile_features(external_stream_gpu_test PRIVATE cxx_std_17)
    add_test(NAME ExternalStreamGpuInterop COMMAND external_stream_gpu_test)
    add_test(NAME ExternalStreamCpuFallback COMMAND external_stream_gpu_test --mode cpu)
    add_test(NAME ExternalStreamInteropOpenFailure COMMAND external_stream_gpu_test --mode open)
    add_test(NAME ExternalStreamInteropRegistrationFailure COMMAND external_stream_gpu_test --mode register)
    add_test(NAME ExternalStreamInteropLockFailure COMMAND external_stream_gpu_test --mode lock)
    add_test(NAME ExternalStreamInteropRuntimeFailure COMMAND external_stream_gpu_test --mode runtime-lock)
    # RS-04: persistent budget pressure that only the stream's own retained generations cause.
    add_test(NAME ExternalStreamRetainedGenerationStarvation COMMAND external_stream_gpu_test --mode reconfigure-lock)
    add_test(NAME ExternalStreamUnsupportedDisplay COMMAND external_stream_gpu_test --mode unsupported)
    # Real hardware with real unrelated OpenGL errors raised before every stream update.
    add_test(NAME ExternalStreamForeignGlErrors COMMAND external_stream_gpu_test --mode gl-foreign-error)
    # Real hardware with one injected OpenGL error attributed to the stream's own operation.
    add_test(NAME ExternalStreamGlInitializationFailure COMMAND external_stream_gpu_test --mode gl-init-error)
    add_test(NAME ExternalStreamGlUploadFailure COMMAND external_stream_gpu_test --mode gl-upload-error)
    add_test(NAME ExternalStreamGlContextLoss COMMAND external_stream_gpu_test --mode gl-context-lost)
    set_tests_properties(ExternalStreamGpuInterop ExternalStreamCpuFallback
        ExternalStreamInteropOpenFailure ExternalStreamInteropRegistrationFailure ExternalStreamInteropLockFailure
        ExternalStreamInteropRuntimeFailure ExternalStreamRetainedGenerationStarvation ExternalStreamUnsupportedDisplay ExternalStreamForeignGlErrors
        ExternalStreamGlInitializationFailure ExternalStreamGlUploadFailure ExternalStreamGlContextLoss
        PROPERTIES TIMEOUT 30 SKIP_RETURN_CODE 77 LABELS "gpu;local" RUN_SERIAL TRUE)
endif()
