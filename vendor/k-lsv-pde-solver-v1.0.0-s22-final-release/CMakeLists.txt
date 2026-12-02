cmake_minimum_required(VERSION 3.21)

project(klsv_pde_solver VERSION 1.0.0 LANGUAGES CXX)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

option(KLSV_BUILD_TESTS "Build the K-LSV test suite" ON)
option(KLSV_BUILD_BENCHMARKS "Build the standalone K-LSV benchmark" ON)
option(KLSV_BUILD_DOCS "Build the Doxygen API documentation" OFF)
option(KLSV_ENABLE_OPENMP "Enable OpenMP parallel kernels" OFF)
option(KLSV_ENABLE_AVX2 "Enable AVX2/FMA compiler flags" OFF)
option(KLSV_ENABLE_SANITIZERS "Enable address and undefined-behaviour sanitizers" OFF)

function(klsv_enable_strict_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /WX /permissive-)
    else()
        target_compile_options(
            ${target}
            PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror
        )
    endif()
endfunction()

add_library(klsv_pde
    src/CraigSneydSolver.cpp
    src/Grid2D.cpp
    src/KLSVParams.cpp
    src/LocalVolatilityTable.cpp
    src/TabulatedLiquiditySurface.cpp
)
add_library(klsv::pde ALIAS klsv_pde)
set_target_properties(klsv_pde PROPERTIES EXPORT_NAME pde)

target_compile_features(klsv_pde PUBLIC cxx_std_20)
target_include_directories(klsv_pde
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)
klsv_enable_strict_warnings(klsv_pde)

if(KLSV_ENABLE_OPENMP)
    find_package(OpenMP REQUIRED COMPONENTS CXX)
    target_link_libraries(klsv_pde PUBLIC OpenMP::OpenMP_CXX)
    target_compile_definitions(klsv_pde PUBLIC KLSV_HAS_OPENMP=1)
endif()

if(KLSV_ENABLE_AVX2)
    include(CheckCXXCompilerFlag)
    if(MSVC)
        check_cxx_compiler_flag("/arch:AVX2" KLSV_COMPILER_HAS_AVX2)
        if(KLSV_COMPILER_HAS_AVX2)
            target_compile_options(klsv_pde PRIVATE /arch:AVX2)
        endif()
    else()
        check_cxx_compiler_flag("-mavx2" KLSV_COMPILER_HAS_AVX2)
        check_cxx_compiler_flag("-mfma" KLSV_COMPILER_HAS_FMA)
        if(KLSV_COMPILER_HAS_AVX2)
            target_compile_options(klsv_pde PRIVATE -mavx2)
        endif()
        if(KLSV_COMPILER_HAS_FMA)
            target_compile_options(klsv_pde PRIVATE -mfma)
        endif()
    endif()
endif()

if(KLSV_ENABLE_SANITIZERS AND NOT MSVC)
    target_compile_options(klsv_pde PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(klsv_pde PUBLIC -fsanitize=address,undefined)
endif()

add_executable(klsv_demo src/main.cpp)
target_link_libraries(klsv_demo PRIVATE klsv::pde)
klsv_enable_strict_warnings(klsv_demo)

if(KLSV_BUILD_BENCHMARKS)
    add_executable(klsv_benchmark benchmarks/benchmark_solver.cpp)
    target_link_libraries(klsv_benchmark PRIVATE klsv::pde)
    klsv_enable_strict_warnings(klsv_benchmark)
endif()

if(KLSV_BUILD_TESTS)
    include(CTest)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/googletest/CMakeLists.txt")
        set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
        add_subdirectory(third_party/googletest EXCLUDE_FROM_ALL)
    else()
        find_package(GTest 1.14 CONFIG REQUIRED)
    endif()

    add_executable(klsv_tests
        tests/test_core.cpp
        tests/test_financial_properties.cpp
        tests/test_grid.cpp
        tests/test_liquidity.cpp
        tests/test_local_volatility.cpp
        tests/test_scenario_matrix.cpp
        tests/test_solver.cpp
        tests/test_thomas.cpp
    )
    target_link_libraries(klsv_tests PRIVATE klsv::pde GTest::gtest_main)
    klsv_enable_strict_warnings(klsv_tests)
    include(GoogleTest)
    gtest_discover_tests(klsv_tests)
endif()

if(KLSV_BUILD_DOCS)
    find_package(Doxygen REQUIRED)
    set(DOXYGEN_GENERATE_HTML YES)
    set(DOXYGEN_GENERATE_LATEX NO)
    set(DOXYGEN_HAVE_DOT NO)
    set(DOXYGEN_QUIET YES)
    set(DOXYGEN_USE_MDFILE_AS_MAINPAGE README.md)
    set(DOXYGEN_WARN_AS_ERROR FAIL_ON_WARNINGS)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(DOXYGEN_INPUT_FILTER "\"${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/doxygen_math_filter.py\"")
    set(DOXYGEN_USE_MATHJAX YES)
    set(DOXYGEN_MATHJAX_FORMAT SVG)
    doxygen_add_docs(
        klsv_docs
        include CHANGELOG.md README.md docs
        COMMENT "Generate the K-LSV API documentation"
    )
endif()

install(TARGETS klsv_pde
    EXPORT klsv_pdeTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
install(DIRECTORY include/klsv DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(EXPORT klsv_pdeTargets
    FILE klsv_pdeTargets.cmake
    NAMESPACE klsv::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/klsv_pde
)

configure_package_config_file(
    cmake/klsv_pdeConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/klsv_pdeConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/klsv_pde
)
write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/klsv_pdeConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)
install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/klsv_pdeConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/klsv_pdeConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/klsv_pde
)
install(FILES CHANGELOG.md LICENSE README.md DESTINATION ${CMAKE_INSTALL_DOCDIR})
install(
    FILES
        docs/numerical_methods.md
        docs/performance.md
        docs/release_notes_1.0.0.md
        docs/validation_report.md
    DESTINATION ${CMAKE_INSTALL_DOCDIR}/docs
)

set(CPACK_PACKAGE_NAME "klsv-pde-solver")
set(CPACK_PACKAGE_VERSION ${PROJECT_VERSION})
set(CPACK_PACKAGE_CONTACT "maximilien.herygers@gmail.com")
set(CPACK_SOURCE_GENERATOR "TGZ")
set(CPACK_SOURCE_PACKAGE_FILE_NAME "klsv-pde-solver-${PROJECT_VERSION}")
set(CPACK_SOURCE_IGNORE_FILES
    "/\\.git/"
    "/build[^/]*/"
    "/\\.DS_Store$"
    "/\\.cache/"
)
include(CPack)

if(KLSV_ENABLE_AVX2 AND NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64|i.86)$")
    message(FATAL_ERROR "KLSV_ENABLE_AVX2 requires an x86 target; this host cannot qualify that instruction set")
endif()
