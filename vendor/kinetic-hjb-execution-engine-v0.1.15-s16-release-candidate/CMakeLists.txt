cmake_minimum_required(VERSION 3.20)

project(
    kinetic_hjb_execution_engine
    VERSION 0.1.15
    DESCRIPTION "Wait-free SPSC kinetic HJB execution-rate engine"
    LANGUAGES CXX)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

option(KINETIC_HJB_BUILD_TESTS "Build the test suite" ON)
option(KINETIC_HJB_BUILD_EXAMPLES "Build examples" ON)
option(KINETIC_HJB_BUILD_BENCHMARKS "Build benchmarks" OFF)
option(KINETIC_HJB_ENABLE_NATIVE_ARCH "Compile development targets for the host CPU" OFF)
option(KINETIC_HJB_ENABLE_FAST_MATH "Enable fast-math on development targets" OFF)
option(KINETIC_HJB_ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(KINETIC_HJB_ENABLE_THREAD_SANITIZER "Enable ThreadSanitizer" OFF)
option(KINETIC_HJB_ENABLE_CODEGEN_AUDIT "Audit generated hot-path code in tests" ON)

add_library(kinetic_hjb INTERFACE)
add_library(kinetic_hjb::kinetic_hjb ALIAS kinetic_hjb)

target_compile_features(kinetic_hjb INTERFACE cxx_std_20)
target_include_directories(
    kinetic_hjb
    INTERFACE
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/generated>
        $<INSTALL_INTERFACE:include>)

file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/generated/kinetic_hjb)
configure_file(
    cmake/version.hpp.in
    ${CMAKE_CURRENT_BINARY_DIR}/generated/kinetic_hjb/version.hpp
    @ONLY)

add_library(kinetic_hjb_development_options INTERFACE)

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(
        kinetic_hjb_development_options
        INTERFACE
            -Wall
            -Wextra
            -Wpedantic
            -Wconversion
            -Wsign-conversion
            -Wshadow
            -Werror)

    if(KINETIC_HJB_ENABLE_NATIVE_ARCH)
        target_compile_options(kinetic_hjb_development_options INTERFACE -march=native)
    endif()

    if(KINETIC_HJB_ENABLE_FAST_MATH)
        target_compile_options(kinetic_hjb_development_options INTERFACE -ffast-math)
    endif()

    if(KINETIC_HJB_ENABLE_SANITIZERS AND KINETIC_HJB_ENABLE_THREAD_SANITIZER)
        message(FATAL_ERROR "Address/UB sanitizers and ThreadSanitizer require separate builds")
    endif()

    if(KINETIC_HJB_ENABLE_SANITIZERS)
        target_compile_options(kinetic_hjb_development_options INTERFACE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(kinetic_hjb_development_options INTERFACE -fsanitize=address,undefined)
    endif()

    if(KINETIC_HJB_ENABLE_THREAD_SANITIZER)
        target_compile_options(kinetic_hjb_development_options INTERFACE -fsanitize=thread -fno-omit-frame-pointer)
        target_link_options(kinetic_hjb_development_options INTERFACE -fsanitize=thread)
    endif()
endif()

if(KINETIC_HJB_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

if(KINETIC_HJB_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()

if(KINETIC_HJB_BUILD_BENCHMARKS)
    add_subdirectory(benchmarks)
endif()

install(
    TARGETS kinetic_hjb
    EXPORT kinetic_hjbTargets
    INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

install(
    DIRECTORY include/
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

install(
    FILES ${CMAKE_CURRENT_BINARY_DIR}/generated/kinetic_hjb/version.hpp
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/kinetic_hjb)

install(
    EXPORT kinetic_hjbTargets
    FILE kinetic_hjbTargets.cmake
    NAMESPACE kinetic_hjb::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/kinetic_hjb)

configure_package_config_file(
    cmake/kinetic_hjbConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/kinetic_hjbConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/kinetic_hjb)

write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/kinetic_hjbConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion)

install(
    FILES
        ${CMAKE_CURRENT_BINARY_DIR}/kinetic_hjbConfig.cmake
        ${CMAKE_CURRENT_BINARY_DIR}/kinetic_hjbConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/kinetic_hjb)
