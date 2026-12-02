cmake_minimum_required(VERSION 3.20)

project(macro_scale_bridge VERSION 0.2.13 LANGUAGES CXX)

include(CTest)
include(CMakePackageConfigHelpers)
include(GNUInstallDirs)

option(MSB_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" ON)
option(MSB_ENABLE_SANITIZERS "Enable AddressSanitizer and UBSanitizer" OFF)
option(MSB_ENABLE_THREAD_SANITIZER "Enable ThreadSanitizer" OFF)
option(MSB_BUILD_TESTS "Build the GoogleTest validation suite" OFF)
option(MSB_BUILD_BENCHMARKS "Build Google Benchmark targets" OFF)
option(MSB_BUILD_DEMO "Build the million-tick demonstration" ON)
option(MSB_BUILD_REPLAY_TOOL "Build the offline market-replay qualifier" OFF)
option(MSB_NATIVE_ARCH "Optimize for the build host CPU" ON)

if(MSB_BUILD_TESTS OR MSB_BUILD_BENCHMARKS)
    include(FetchContent)
endif()

if(MSB_ENABLE_SANITIZERS AND MSB_ENABLE_THREAD_SANITIZER)
    message(FATAL_ERROR
        "MSB_ENABLE_SANITIZERS and MSB_ENABLE_THREAD_SANITIZER are mutually exclusive")
endif()

if(MSB_BUILD_TESTS AND NOT BUILD_TESTING)
    message(FATAL_ERROR "MSB_BUILD_TESTS requires BUILD_TESTING=ON")
endif()

if(MSB_BUILD_REPLAY_TOOL AND NOT BUILD_TESTING)
    message(FATAL_ERROR "MSB_BUILD_REPLAY_TOOL requires BUILD_TESTING=ON")
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options(
        -Wall
        -Wextra
        -Wconversion
        -Wshadow
        -Wpedantic
    )
    if(MSB_WARNINGS_AS_ERRORS)
        add_compile_options(-Werror)
    endif()
    if(MSB_NATIVE_ARCH)
        add_compile_options(-march=native)
    endif()
endif()

include(CheckIPOSupported)
check_ipo_supported(RESULT MSB_IPO_SUPPORTED OUTPUT MSB_IPO_ERROR)
if(MSB_IPO_SUPPORTED)
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
endif()

add_library(macro_scale_bridge STATIC
    src/FilteredMartingaleEngine.cpp
)
add_library(macro_scale_bridge::macro_scale_bridge ALIAS macro_scale_bridge)

target_include_directories(macro_scale_bridge PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/macro_scale_bridge>"
)

target_compile_features(macro_scale_bridge PUBLIC cxx_std_20)

if(MSB_ENABLE_SANITIZERS AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(macro_scale_bridge PUBLIC
        -fsanitize=address,undefined
        -fno-omit-frame-pointer
    )
    target_link_options(macro_scale_bridge PUBLIC
        -fsanitize=address,undefined
    )
endif()

if(MSB_ENABLE_THREAD_SANITIZER)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        message(FATAL_ERROR "ThreadSanitizer requires GCC or Clang")
    endif()
    target_compile_options(macro_scale_bridge PUBLIC
        -fsanitize=thread
        -fno-omit-frame-pointer
    )
    target_link_options(macro_scale_bridge PUBLIC -fsanitize=thread)
endif()

if(MSB_BUILD_DEMO)
    add_executable(fmd_benchmark main.cpp)
    target_link_libraries(fmd_benchmark PRIVATE macro_scale_bridge)
endif()

if(BUILD_TESTING)
    add_executable(fmd_phase1_smoke tests/spsc_basic_smoke.cpp)
    target_link_libraries(fmd_phase1_smoke PRIVATE macro_scale_bridge)

    add_library(fmd_reference STATIC
        tests/FilteredMartingaleReference.cpp
        tests/ReferenceStatistics.cpp
        tools/MarketReplay.cpp
    )
    target_link_libraries(fmd_reference PUBLIC macro_scale_bridge)
    target_include_directories(fmd_reference PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/tests"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools"
    )
    target_compile_features(fmd_reference PUBLIC cxx_std_20)

    add_executable(fmd_reference_smoke
        tests/reference_statistics_smoke.cpp
    )
    target_link_libraries(fmd_reference_smoke PRIVATE fmd_reference)

    add_executable(fmd_reference_engine_smoke
        tests/reference_engine_smoke.cpp
    )
    target_link_libraries(fmd_reference_engine_smoke PRIVATE fmd_reference)

    add_executable(fmd_input_boundary_smoke
        tests/input_boundary_smoke.cpp
    )
    target_link_libraries(fmd_input_boundary_smoke PRIVATE fmd_reference)

    add_executable(fmd_engine_parity_smoke
        tests/engine_parity_smoke.cpp
    )
    target_link_libraries(fmd_engine_parity_smoke PRIVATE fmd_reference)

    add_executable(fmd_horizon_bank_parity_smoke
        tests/horizon_bank_parity_smoke.cpp
    )
    target_link_libraries(fmd_horizon_bank_parity_smoke PRIVATE fmd_reference)

    add_executable(fmd_engine_behavior_smoke
        tests/engine_behavior_smoke.cpp
    )
    target_link_libraries(fmd_engine_behavior_smoke PRIVATE macro_scale_bridge)

    add_executable(fmd_config_validation_smoke
        tests/config_validation_smoke.cpp
    )
    target_link_libraries(fmd_config_validation_smoke PRIVATE macro_scale_bridge)

    add_executable(fmd_spsc_concurrency_smoke
        tests/spsc_concurrency_smoke.cpp
    )
    target_link_libraries(fmd_spsc_concurrency_smoke PRIVATE macro_scale_bridge)

    add_executable(fmd_spsc_wraparound_smoke
        tests/spsc_wraparound_smoke.cpp
    )
    target_link_libraries(fmd_spsc_wraparound_smoke PRIVATE macro_scale_bridge)

    add_executable(fmd_pipeline_smoke
        tests/pipeline_smoke.cpp
    )
    target_link_libraries(fmd_pipeline_smoke PRIVATE macro_scale_bridge)

    add_executable(fmd_history_wraparound_smoke
        tests/history_wraparound_smoke.cpp
    )
    target_link_libraries(fmd_history_wraparound_smoke PRIVATE macro_scale_bridge)

    add_executable(fmd_hot_path_allocation_smoke
        tests/hot_path_allocation_smoke.cpp
    )
    target_link_libraries(fmd_hot_path_allocation_smoke PRIVATE macro_scale_bridge)

    add_executable(fmd_robust_approximation_report
        tests/robust_approximation_report.cpp
    )
    target_link_libraries(fmd_robust_approximation_report PRIVATE fmd_reference)

    add_executable(fmd_market_replay_smoke
        tests/market_replay_smoke.cpp
    )
    target_link_libraries(fmd_market_replay_smoke PRIVATE fmd_reference)

    if(MSB_BUILD_REPLAY_TOOL)
        add_executable(fmd_market_replay tools/fmd_market_replay.cpp)
        target_link_libraries(fmd_market_replay PRIVATE fmd_reference)
    endif()

    add_test(NAME phase1_spsc_smoke COMMAND fmd_phase1_smoke)
    add_test(NAME phase2_reference_statistics_smoke COMMAND fmd_reference_smoke)
    add_test(NAME phase2_reference_engine_smoke COMMAND fmd_reference_engine_smoke)
    add_test(NAME phase4_input_boundary_smoke COMMAND fmd_input_boundary_smoke)
    add_test(NAME phase3_engine_parity_smoke COMMAND fmd_engine_parity_smoke)
    add_test(NAME phase3_horizon_bank_parity_smoke
        COMMAND fmd_horizon_bank_parity_smoke)
    add_test(NAME phase4_engine_behavior_smoke COMMAND fmd_engine_behavior_smoke)
    add_test(NAME phase4_config_validation_smoke
        COMMAND fmd_config_validation_smoke)
    add_test(NAME phase5_spsc_concurrency_smoke COMMAND fmd_spsc_concurrency_smoke)
    add_test(NAME phase5_spsc_wraparound_smoke COMMAND fmd_spsc_wraparound_smoke)
    add_test(NAME phase5_pipeline_smoke COMMAND fmd_pipeline_smoke)
    add_test(NAME phase5_history_wraparound_smoke
        COMMAND fmd_history_wraparound_smoke)
    add_test(NAME phase5_hot_path_allocation_smoke COMMAND fmd_hot_path_allocation_smoke)
    add_test(NAME phase2_robust_approximation_report
        COMMAND fmd_robust_approximation_report)
    add_test(NAME phase7_market_replay_smoke COMMAND fmd_market_replay_smoke)
endif()

if(MSB_BUILD_TESTS)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/googletest/CMakeLists.txt")
        add_subdirectory(third_party/googletest EXCLUDE_FROM_ALL)
    else()
        FetchContent_Declare(
            googletest
            URL https://github.com/google/googletest/archive/refs/tags/v1.17.0.tar.gz
            DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        )
        FetchContent_MakeAvailable(googletest)
    endif()

    add_executable(fmd_google_tests tests/engine_gtest.cpp)
    target_link_libraries(fmd_google_tests PRIVATE fmd_reference GTest::gtest_main)

    include(GoogleTest)
    gtest_discover_tests(fmd_google_tests)
endif()

if(MSB_BUILD_BENCHMARKS)
    set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
    set(BENCHMARK_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/googlebenchmark/CMakeLists.txt")
        add_subdirectory(third_party/googlebenchmark EXCLUDE_FROM_ALL)
    else()
        FetchContent_Declare(
            googlebenchmark
            URL https://github.com/google/benchmark/archive/refs/tags/v1.9.5.tar.gz
            DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        )
        FetchContent_MakeAvailable(googlebenchmark)
    endif()

    add_executable(fmd_google_benchmark benchmarks/engine_benchmark.cpp)
    target_link_libraries(fmd_google_benchmark PRIVATE
        macro_scale_bridge
        benchmark::benchmark
    )
endif()

configure_package_config_file(
    cmake/macro_scale_bridgeConfig.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/macro_scale_bridgeConfig.cmake"
    INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/macro_scale_bridge"
)
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/macro_scale_bridgeConfigVersion.cmake"
    VERSION "${PROJECT_VERSION}"
    COMPATIBILITY SameMajorVersion
)

install(TARGETS macro_scale_bridge
    EXPORT macro_scale_bridgeTargets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
)
install(FILES include/FilteredMartingaleEngine.h
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/macro_scale_bridge"
)
install(EXPORT macro_scale_bridgeTargets
    FILE macro_scale_bridgeTargets.cmake
    NAMESPACE macro_scale_bridge::
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/macro_scale_bridge"
)
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/macro_scale_bridgeConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/macro_scale_bridgeConfigVersion.cmake"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/macro_scale_bridge"
)
