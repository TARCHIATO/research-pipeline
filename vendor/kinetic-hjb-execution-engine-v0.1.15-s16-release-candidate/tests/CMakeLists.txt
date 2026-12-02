add_executable(kinetic_hjb_tests test_types.cpp)
target_link_libraries(
    kinetic_hjb_tests
    PRIVATE
        kinetic_hjb::kinetic_hjb
        kinetic_hjb_development_options)

add_test(NAME kinetic_hjb_tests COMMAND kinetic_hjb_tests)

add_executable(kinetic_hjb_numerics_tests test_numerics.cpp)
target_link_libraries(
    kinetic_hjb_numerics_tests
    PRIVATE
        kinetic_hjb::kinetic_hjb
        kinetic_hjb_development_options)

add_test(NAME kinetic_hjb_numerics_tests COMMAND kinetic_hjb_numerics_tests)

add_executable(kinetic_hjb_engine_tests test_engine.cpp)
target_link_libraries(
    kinetic_hjb_engine_tests
    PRIVATE
        kinetic_hjb::kinetic_hjb
        kinetic_hjb_development_options)

add_test(NAME kinetic_hjb_engine_tests COMMAND kinetic_hjb_engine_tests)

find_package(Threads REQUIRED)

add_executable(kinetic_hjb_concurrency_tests test_concurrency.cpp)
target_link_libraries(
    kinetic_hjb_concurrency_tests
    PRIVATE
        kinetic_hjb::kinetic_hjb
        kinetic_hjb_development_options
        Threads::Threads)

add_test(NAME kinetic_hjb_concurrency_tests COMMAND kinetic_hjb_concurrency_tests)

add_executable(kinetic_hjb_allocation_tests test_allocation.cpp)
target_link_libraries(
    kinetic_hjb_allocation_tests
    PRIVATE
        kinetic_hjb::kinetic_hjb
        kinetic_hjb_development_options)

add_test(NAME kinetic_hjb_allocation_tests COMMAND kinetic_hjb_allocation_tests)

add_executable(kinetic_hjb_reference_tests test_reference.cpp)
target_link_libraries(
    kinetic_hjb_reference_tests
    PRIVATE
        kinetic_hjb::kinetic_hjb
        kinetic_hjb_development_options)

add_test(NAME kinetic_hjb_reference_tests COMMAND kinetic_hjb_reference_tests)

add_executable(kinetic_hjb_temporal_tests test_temporal.cpp)
target_link_libraries(
    kinetic_hjb_temporal_tests
    PRIVATE
        kinetic_hjb::kinetic_hjb
        kinetic_hjb_development_options)

add_test(NAME kinetic_hjb_temporal_tests COMMAND kinetic_hjb_temporal_tests)

add_executable(kinetic_hjb_grid_size_tests test_grid_sizes.cpp)
target_link_libraries(
    kinetic_hjb_grid_size_tests
    PRIVATE
        kinetic_hjb::kinetic_hjb
        kinetic_hjb_development_options)

add_test(NAME kinetic_hjb_grid_size_tests COMMAND kinetic_hjb_grid_size_tests)

add_executable(kinetic_hjb_evaluation_tests test_evaluation.cpp)
target_link_libraries(
    kinetic_hjb_evaluation_tests
    PRIVATE
        kinetic_hjb::kinetic_hjb
        kinetic_hjb_development_options)

add_test(NAME kinetic_hjb_evaluation_tests COMMAND kinetic_hjb_evaluation_tests)

add_executable(kinetic_hjb_replay_tests test_replay.cpp)
target_link_libraries(
    kinetic_hjb_replay_tests
    PRIVATE
        kinetic_hjb::kinetic_hjb
        kinetic_hjb_development_options)

add_test(NAME kinetic_hjb_replay_tests COMMAND kinetic_hjb_replay_tests)

add_executable(kinetic_hjb_diagnostics_tests test_diagnostics.cpp)
target_link_libraries(
    kinetic_hjb_diagnostics_tests
    PRIVATE
        kinetic_hjb::kinetic_hjb
        kinetic_hjb_development_options
        Threads::Threads)

add_test(NAME kinetic_hjb_diagnostics_tests COMMAND kinetic_hjb_diagnostics_tests)

if(KINETIC_HJB_ENABLE_CODEGEN_AUDIT AND UNIX)
    add_test(
        NAME kinetic_hjb_codegen_audit
        COMMAND
            sh
            ${PROJECT_SOURCE_DIR}/tools/audit_hot_path.sh
            ${CMAKE_CXX_COMPILER}
            ${PROJECT_SOURCE_DIR}
            ${CMAKE_CURRENT_BINARY_DIR}/codegen-audit)
endif()
