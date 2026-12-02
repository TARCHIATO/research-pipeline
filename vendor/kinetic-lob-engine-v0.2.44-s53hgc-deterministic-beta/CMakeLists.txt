cmake_minimum_required(VERSION 3.20)
project(kinetic_lob_engine VERSION 0.1.0 LANGUAGES CXX)

option(KINETIC_BUILD_TESTS "Build Kinetic unit tests" ON)
option(KINETIC_ENABLE_AVX512 "Compile the AVX-512 density kernel" OFF)
option(KINETIC_BUILD_BENCHMARKS "Build Kinetic microbenchmarks" ON)
option(KINETIC_ENABLE_ASAN "Enable AddressSanitizer" OFF)
option(KINETIC_ENABLE_UBSAN "Enable UndefinedBehaviorSanitizer" OFF)
option(KINETIC_ENABLE_TSAN "Enable ThreadSanitizer" OFF)

if(KINETIC_ENABLE_ASAN)
    add_compile_options(-fsanitize=address -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address)
endif()
if(KINETIC_ENABLE_UBSAN)
    add_compile_options(-fsanitize=undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=undefined)
endif()
if(KINETIC_ENABLE_TSAN)
    add_compile_options(-fsanitize=thread -fno-omit-frame-pointer)
    add_link_options(-fsanitize=thread)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(kinetic_contract STATIC
    src/contract/CanonicalRecord.cpp
    src/ipc/ControlBlock.cpp
    src/ipc/SharedMemoryRegion.cpp
    src/sequencing/SequenceAnalyzer.cpp
    src/snapshot/SnapshotBuffer.cpp
    src/sph/DensityEngine.cpp
    src/pde/OperatorSplitSolver.cpp
    src/pde/PdeForcingModel.cpp
    src/pde/PdeAcceptanceGate.cpp
    src/pde/BoundedPdeStepper.cpp
    src/features/FeatureEngine.cpp
    src/features/DecayedOfi.cpp
    src/features/MultiHorizonOfi.cpp
    src/features/OfiDeploymentGate.cpp
    src/features/MultiHorizonPressure.cpp
    src/features/PressureDeploymentGate.cpp
    src/signal/DeterministicSignal.cpp
    src/signal/PressureSignal.cpp
    src/signal/SignalDeploymentGate.cpp
    src/signal/SignalPublication.cpp
    src/signal/SignalEpochGate.cpp
    src/signal/SignalOutputConsumer.cpp
    src/signal/SignalWireCodec.cpp
    src/signal/SignalQuarantineArchive.cpp
    src/signal/SignalQuarantineArchiveAudit.cpp
    src/signal/SignalQuarantineArchiveRecord.cpp
    src/signal/SignalQuarantineReplayAuthorization.cpp
    src/signal/SignalQuarantineReplayCandidate.cpp
    src/signal/SignalQuarantineOfflineReplay.cpp
    src/signal/SignalQuarantineOfflineReplayCommand.cpp
    src/signal/SignalQuarantineOfflineReplaySession.cpp
    src/signal/SignalQuarantineOfflineReplaySupervisor.cpp
    src/signal/SignalQuarantineOfflineTranscriptCodec.cpp
    src/signal/SignalTransportSession.cpp
    src/signal/SignalSessionWireCodec.cpp
    src/sph/VectorizedDensityEngine.cpp
    src/sph/WendlandC2Kernel.cpp
    src/performance/HostClock.cpp
)

if(UNIX)
    target_sources(kinetic_contract PRIVATE
        src/signal/PosixSignalQuarantineOfflineReplayBridge.cpp
        src/signal/PosixSignalQuarantineOfflineTranscriptArchive.cpp
        src/signal/PosixSignalQuarantineOfflineTranscriptVerifier.cpp
        src/signal/PosixSignalQuarantineArchive.cpp
        src/signal/PosixSignalQuarantineArchiveScanner.cpp
        src/signal/UnixDatagramSignalEndpoint.cpp
        src/signal/UnixDatagramSignalReceiver.cpp
        src/signal/UnixDatagramSignalSessionBinding.cpp
        src/signal/UnixDatagramSignalSessionCoordinator.cpp)
endif()

target_include_directories(kinetic_contract PUBLIC include)
target_compile_features(kinetic_contract PUBLIC cxx_std_20)
target_compile_options(kinetic_contract PRIVATE
    -Wall -Wextra -Wpedantic -Wconversion -Wshadow
)

if(KINETIC_ENABLE_AVX512)
    target_compile_definitions(kinetic_contract PRIVATE KINETIC_ENABLE_AVX512=1)
    target_compile_options(kinetic_contract PRIVATE -mavx512f -mfma)
endif()

if(KINETIC_BUILD_TESTS)
    # Tests must keep their runtime checks in Release builds as well.
    add_compile_options(-UNDEBUG)
    enable_testing()
    add_executable(test_contract tests/test_contract.cpp)
    target_link_libraries(test_contract PRIVATE kinetic_contract)
    target_compile_options(test_contract PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME contract COMMAND test_contract)

    add_executable(test_spsc_ring tests/test_spsc_ring.cpp)
    target_link_libraries(test_spsc_ring PRIVATE kinetic_contract)
    target_compile_options(test_spsc_ring PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME spsc_ring COMMAND test_spsc_ring)

    add_executable(test_sequence_analyzer tests/test_sequence_analyzer.cpp)
    target_link_libraries(test_sequence_analyzer PRIVATE kinetic_contract)
    target_compile_options(test_sequence_analyzer PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME sequence_analyzer COMMAND test_sequence_analyzer)

    add_executable(test_snapshot_buffer tests/test_snapshot_buffer.cpp)
    target_link_libraries(test_snapshot_buffer PRIVATE kinetic_contract)
    target_compile_options(test_snapshot_buffer PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME snapshot_buffer COMMAND test_snapshot_buffer)

    add_executable(test_shadow_order_book tests/test_shadow_order_book.cpp)
    target_link_libraries(test_shadow_order_book PRIVATE kinetic_contract)
    target_compile_options(test_shadow_order_book PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME shadow_order_book COMMAND test_shadow_order_book)

    add_executable(test_grid_density tests/test_grid_density.cpp)
    target_link_libraries(test_grid_density PRIVATE kinetic_contract)
    target_compile_options(test_grid_density PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME grid_density COMMAND test_grid_density)

    add_executable(test_wendland_c2_kernel
        tests/test_wendland_c2_kernel.cpp)
    target_link_libraries(test_wendland_c2_kernel PRIVATE kinetic_contract)
    target_compile_options(test_wendland_c2_kernel PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME wendland_c2_kernel COMMAND test_wendland_c2_kernel)

    add_executable(test_density_diagnostics
        tests/test_density_diagnostics.cpp)
    target_link_libraries(test_density_diagnostics PRIVATE kinetic_contract)
    target_compile_options(test_density_diagnostics PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME density_diagnostics COMMAND test_density_diagnostics)

    add_executable(test_operator_split_solver tests/test_operator_split_solver.cpp)
    target_link_libraries(test_operator_split_solver PRIVATE kinetic_contract)
    target_compile_options(test_operator_split_solver PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME operator_split_solver COMMAND test_operator_split_solver)

    add_executable(test_pde_forcing_model tests/test_pde_forcing_model.cpp)
    target_link_libraries(test_pde_forcing_model PRIVATE kinetic_contract)
    target_compile_options(test_pde_forcing_model PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME pde_forcing_model COMMAND test_pde_forcing_model)

    add_executable(test_pde_acceptance_gate
        tests/test_pde_acceptance_gate.cpp)
    target_link_libraries(test_pde_acceptance_gate PRIVATE kinetic_contract)
    target_compile_options(test_pde_acceptance_gate PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME pde_acceptance_gate COMMAND test_pde_acceptance_gate)

    add_executable(test_bounded_pde_stepper
        tests/test_bounded_pde_stepper.cpp)
    target_link_libraries(test_bounded_pde_stepper PRIVATE kinetic_contract)
    target_compile_options(test_bounded_pde_stepper PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME bounded_pde_stepper COMMAND test_bounded_pde_stepper)

    add_executable(test_kinetic_pipeline tests/test_kinetic_pipeline.cpp)
    target_link_libraries(test_kinetic_pipeline PRIVATE kinetic_contract)
    target_compile_options(test_kinetic_pipeline PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME kinetic_pipeline COMMAND test_kinetic_pipeline)

    add_executable(test_pipeline_pde_runtime
        tests/test_pipeline_pde_runtime.cpp)
    target_link_libraries(test_pipeline_pde_runtime PRIVATE kinetic_contract)
    target_compile_options(test_pipeline_pde_runtime PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME pipeline_pde_runtime COMMAND test_pipeline_pde_runtime)

    add_executable(test_pipeline_bounded_pde
        tests/test_pipeline_bounded_pde.cpp)
    target_link_libraries(test_pipeline_bounded_pde PRIVATE kinetic_contract)
    target_compile_options(test_pipeline_bounded_pde PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME pipeline_bounded_pde COMMAND test_pipeline_bounded_pde)

    add_executable(test_feature_engine tests/test_feature_engine.cpp)
    target_link_libraries(test_feature_engine PRIVATE kinetic_contract)
    target_compile_options(test_feature_engine PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME feature_engine COMMAND test_feature_engine)

    add_executable(test_decayed_ofi tests/test_decayed_ofi.cpp)
    target_link_libraries(test_decayed_ofi PRIVATE kinetic_contract)
    target_compile_options(test_decayed_ofi PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME decayed_ofi COMMAND test_decayed_ofi)

    add_executable(test_pipeline_stationary_ofi
        tests/test_pipeline_stationary_ofi.cpp)
    target_link_libraries(test_pipeline_stationary_ofi PRIVATE kinetic_contract)
    target_compile_options(test_pipeline_stationary_ofi PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME pipeline_stationary_ofi COMMAND test_pipeline_stationary_ofi)

    add_executable(test_multi_horizon_ofi
        tests/test_multi_horizon_ofi.cpp)
    target_link_libraries(test_multi_horizon_ofi PRIVATE kinetic_contract)
    target_compile_options(test_multi_horizon_ofi PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME multi_horizon_ofi COMMAND test_multi_horizon_ofi)

    add_executable(test_pipeline_multi_horizon_ofi
        tests/test_pipeline_multi_horizon_ofi.cpp)
    target_link_libraries(test_pipeline_multi_horizon_ofi PRIVATE kinetic_contract)
    target_compile_options(test_pipeline_multi_horizon_ofi PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME pipeline_multi_horizon_ofi
        COMMAND test_pipeline_multi_horizon_ofi)

    add_executable(test_ofi_deployment_gate
        tests/test_ofi_deployment_gate.cpp)
    target_link_libraries(test_ofi_deployment_gate PRIVATE kinetic_contract)
    target_compile_options(test_ofi_deployment_gate PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME ofi_deployment_gate COMMAND test_ofi_deployment_gate)

    add_executable(test_pipeline_ofi_deployment
        tests/test_pipeline_ofi_deployment.cpp)
    target_link_libraries(test_pipeline_ofi_deployment PRIVATE kinetic_contract)
    target_compile_options(test_pipeline_ofi_deployment PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME pipeline_ofi_deployment COMMAND test_pipeline_ofi_deployment)

    add_executable(test_multi_horizon_pressure
        tests/test_multi_horizon_pressure.cpp)
    target_link_libraries(test_multi_horizon_pressure PRIVATE kinetic_contract)
    target_compile_options(test_multi_horizon_pressure PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME multi_horizon_pressure COMMAND test_multi_horizon_pressure)

    add_executable(test_pipeline_multi_horizon_pressure
        tests/test_pipeline_multi_horizon_pressure.cpp)
    target_link_libraries(test_pipeline_multi_horizon_pressure
        PRIVATE kinetic_contract)
    target_compile_options(test_pipeline_multi_horizon_pressure PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME pipeline_multi_horizon_pressure
        COMMAND test_pipeline_multi_horizon_pressure)

    add_executable(test_pressure_deployment_gate
        tests/test_pressure_deployment_gate.cpp)
    target_link_libraries(test_pressure_deployment_gate PRIVATE kinetic_contract)
    target_compile_options(test_pressure_deployment_gate PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME pressure_deployment_gate COMMAND test_pressure_deployment_gate)

    add_executable(test_pipeline_pressure_deployment
        tests/test_pipeline_pressure_deployment.cpp)
    target_link_libraries(test_pipeline_pressure_deployment
        PRIVATE kinetic_contract)
    target_compile_options(test_pipeline_pressure_deployment PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME pipeline_pressure_deployment
        COMMAND test_pipeline_pressure_deployment)

    add_executable(test_deterministic_signal tests/test_deterministic_signal.cpp)
    target_link_libraries(test_deterministic_signal PRIVATE kinetic_contract)
    target_compile_options(test_deterministic_signal PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME deterministic_signal COMMAND test_deterministic_signal)

    add_executable(test_pressure_signal tests/test_pressure_signal.cpp)
    target_link_libraries(test_pressure_signal PRIVATE kinetic_contract)
    target_compile_options(test_pressure_signal PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME pressure_signal COMMAND test_pressure_signal)

    add_executable(test_pipeline_pressure_signal
        tests/test_pipeline_pressure_signal.cpp)
    target_link_libraries(test_pipeline_pressure_signal PRIVATE kinetic_contract)
    target_compile_options(test_pipeline_pressure_signal PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME pipeline_pressure_signal COMMAND test_pipeline_pressure_signal)

    add_executable(test_signal_deployment_gate
        tests/test_signal_deployment_gate.cpp)
    target_link_libraries(test_signal_deployment_gate PRIVATE kinetic_contract)
    target_compile_options(test_signal_deployment_gate PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME signal_deployment_gate COMMAND test_signal_deployment_gate)

    add_executable(test_pipeline_signal_deployment
        tests/test_pipeline_signal_deployment.cpp)
    target_link_libraries(test_pipeline_signal_deployment PRIVATE kinetic_contract)
    target_compile_options(test_pipeline_signal_deployment PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME pipeline_signal_deployment
        COMMAND test_pipeline_signal_deployment)

    add_executable(test_signal_publication tests/test_signal_publication.cpp)
    target_link_libraries(test_signal_publication PRIVATE kinetic_contract)
    target_compile_options(test_signal_publication PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME signal_publication COMMAND test_signal_publication)

    add_executable(test_signal_publication_queue
        tests/test_signal_publication_queue.cpp)
    target_link_libraries(test_signal_publication_queue PRIVATE kinetic_contract)
    target_compile_options(test_signal_publication_queue PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME signal_publication_queue COMMAND test_signal_publication_queue)

    add_executable(test_signal_epoch_gate tests/test_signal_epoch_gate.cpp)
    target_link_libraries(test_signal_epoch_gate PRIVATE kinetic_contract)
    target_compile_options(test_signal_epoch_gate PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME signal_epoch_gate COMMAND test_signal_epoch_gate)

    add_executable(test_signal_output_consumer
        tests/test_signal_output_consumer.cpp)
    target_link_libraries(test_signal_output_consumer PRIVATE kinetic_contract)
    target_compile_options(test_signal_output_consumer PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME signal_output_consumer COMMAND test_signal_output_consumer)

    add_executable(test_signal_wire_codec tests/test_signal_wire_codec.cpp)
    target_link_libraries(test_signal_wire_codec PRIVATE kinetic_contract)
    target_compile_options(test_signal_wire_codec PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME signal_wire_codec COMMAND test_signal_wire_codec)

    add_executable(test_signal_quarantine_archive
        tests/test_signal_quarantine_archive.cpp)
    target_link_libraries(test_signal_quarantine_archive
        PRIVATE kinetic_contract)
    target_compile_options(test_signal_quarantine_archive PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME signal_quarantine_archive
        COMMAND test_signal_quarantine_archive)

    add_executable(test_signal_quarantine_archive_record
        tests/test_signal_quarantine_archive_record.cpp)
    target_link_libraries(test_signal_quarantine_archive_record
        PRIVATE kinetic_contract)
    target_compile_options(test_signal_quarantine_archive_record PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME signal_quarantine_archive_record
        COMMAND test_signal_quarantine_archive_record)

    add_executable(test_signal_quarantine_archive_audit
        tests/test_signal_quarantine_archive_audit.cpp)
    target_link_libraries(test_signal_quarantine_archive_audit
        PRIVATE kinetic_contract)
    target_compile_options(test_signal_quarantine_archive_audit PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME signal_quarantine_archive_audit
        COMMAND test_signal_quarantine_archive_audit)

    add_executable(test_signal_quarantine_replay_candidate
        tests/test_signal_quarantine_replay_candidate.cpp)
    target_link_libraries(test_signal_quarantine_replay_candidate
        PRIVATE kinetic_contract)
    target_compile_options(test_signal_quarantine_replay_candidate PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME signal_quarantine_replay_candidate
        COMMAND test_signal_quarantine_replay_candidate)

    add_executable(test_signal_quarantine_replay_authorization
        tests/test_signal_quarantine_replay_authorization.cpp)
    target_link_libraries(test_signal_quarantine_replay_authorization
        PRIVATE kinetic_contract)
    target_compile_options(test_signal_quarantine_replay_authorization PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME signal_quarantine_replay_authorization
        COMMAND test_signal_quarantine_replay_authorization)

    add_executable(test_signal_quarantine_offline_replay
        tests/test_signal_quarantine_offline_replay.cpp)
    target_link_libraries(test_signal_quarantine_offline_replay
        PRIVATE kinetic_contract)
    target_compile_options(test_signal_quarantine_offline_replay PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME signal_quarantine_offline_replay
        COMMAND test_signal_quarantine_offline_replay)

    add_executable(test_signal_quarantine_offline_replay_session
        tests/test_signal_quarantine_offline_replay_session.cpp)
    target_link_libraries(test_signal_quarantine_offline_replay_session
        PRIVATE kinetic_contract)
    target_compile_options(test_signal_quarantine_offline_replay_session PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME signal_quarantine_offline_replay_session
        COMMAND test_signal_quarantine_offline_replay_session)

    add_executable(test_signal_quarantine_offline_replay_command
        tests/test_signal_quarantine_offline_replay_command.cpp)
    target_link_libraries(test_signal_quarantine_offline_replay_command
        PRIVATE kinetic_contract)
    target_compile_options(test_signal_quarantine_offline_replay_command PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME signal_quarantine_offline_replay_command
        COMMAND test_signal_quarantine_offline_replay_command)

    add_executable(test_signal_quarantine_offline_replay_supervisor
        tests/test_signal_quarantine_offline_replay_supervisor.cpp)
    target_link_libraries(test_signal_quarantine_offline_replay_supervisor
        PRIVATE kinetic_contract)
    target_compile_options(
        test_signal_quarantine_offline_replay_supervisor PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME signal_quarantine_offline_replay_supervisor
        COMMAND test_signal_quarantine_offline_replay_supervisor)

    add_executable(test_signal_quarantine_offline_transcript_codec
        tests/test_signal_quarantine_offline_transcript_codec.cpp)
    target_link_libraries(test_signal_quarantine_offline_transcript_codec
        PRIVATE kinetic_contract)
    target_compile_options(test_signal_quarantine_offline_transcript_codec
        PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
    add_test(NAME signal_quarantine_offline_transcript_codec
        COMMAND test_signal_quarantine_offline_transcript_codec)

    add_executable(test_signal_wire_adapter tests/test_signal_wire_adapter.cpp)
    target_link_libraries(test_signal_wire_adapter PRIVATE kinetic_contract)
    target_compile_options(test_signal_wire_adapter PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME signal_wire_adapter COMMAND test_signal_wire_adapter)

    add_executable(test_signal_transport_pump
        tests/test_signal_transport_pump.cpp)
    target_link_libraries(test_signal_transport_pump PRIVATE kinetic_contract)
    target_compile_options(test_signal_transport_pump PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME signal_transport_pump COMMAND test_signal_transport_pump)

    add_executable(test_kernel_drop_counter tests/test_kernel_drop_counter.cpp)
    target_link_libraries(test_kernel_drop_counter PRIVATE kinetic_contract)
    target_compile_options(test_kernel_drop_counter PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME kernel_drop_counter COMMAND test_kernel_drop_counter)

    add_executable(test_signal_transport_session
        tests/test_signal_transport_session.cpp)
    target_link_libraries(test_signal_transport_session PRIVATE kinetic_contract)
    target_compile_options(test_signal_transport_session PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME signal_transport_session COMMAND test_signal_transport_session)

    add_executable(test_signal_session_wire_codec
        tests/test_signal_session_wire_codec.cpp)
    target_link_libraries(test_signal_session_wire_codec
        PRIVATE kinetic_contract)
    target_compile_options(test_signal_session_wire_codec PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME signal_session_wire_codec
        COMMAND test_signal_session_wire_codec)

    add_executable(test_pipeline_signal_publication
        tests/test_pipeline_signal_publication.cpp)
    target_link_libraries(test_pipeline_signal_publication PRIVATE kinetic_contract)
    target_compile_options(test_pipeline_signal_publication PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME pipeline_signal_publication
        COMMAND test_pipeline_signal_publication)

    add_executable(test_pipeline_signal_delivery
        tests/test_pipeline_signal_delivery.cpp)
    target_link_libraries(test_pipeline_signal_delivery PRIVATE kinetic_contract)
    target_compile_options(test_pipeline_signal_delivery PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME pipeline_signal_delivery COMMAND test_pipeline_signal_delivery)

    add_executable(test_vectorized_density tests/test_vectorized_density.cpp)
    target_link_libraries(test_vectorized_density PRIVATE kinetic_contract)
    target_compile_options(test_vectorized_density PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME vectorized_density COMMAND test_vectorized_density)

    add_executable(test_conservative_density_parity
        tests/test_conservative_density_parity.cpp)
    target_link_libraries(test_conservative_density_parity PRIVATE kinetic_contract)
    target_compile_options(test_conservative_density_parity PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME conservative_density_parity
        COMMAND test_conservative_density_parity)

    add_executable(test_density_parity_gate
        tests/test_density_parity_gate.cpp)
    target_link_libraries(test_density_parity_gate PRIVATE kinetic_contract)
    target_compile_options(test_density_parity_gate PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME density_parity_gate COMMAND test_density_parity_gate)

    add_executable(test_pipeline_density_oracle
        tests/test_pipeline_density_oracle.cpp)
    target_link_libraries(test_pipeline_density_oracle PRIVATE kinetic_contract)
    target_compile_options(test_pipeline_density_oracle PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME pipeline_density_oracle COMMAND test_pipeline_density_oracle)

    add_executable(test_density_oracle_sampling
        tests/test_density_oracle_sampling.cpp)
    target_link_libraries(test_density_oracle_sampling PRIVATE kinetic_contract)
    target_compile_options(test_density_oracle_sampling PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME density_oracle_sampling COMMAND test_density_oracle_sampling)

    add_executable(test_density_evaluation_scheduler
        tests/test_density_evaluation_scheduler.cpp)
    target_link_libraries(test_density_evaluation_scheduler PRIVATE kinetic_contract)
    target_compile_options(test_density_evaluation_scheduler PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME density_evaluation_scheduler
        COMMAND test_density_evaluation_scheduler)

    add_executable(test_scheduled_density_pipeline
        tests/test_scheduled_density_pipeline.cpp)
    target_link_libraries(test_scheduled_density_pipeline PRIVATE kinetic_contract)
    target_compile_options(test_scheduled_density_pipeline PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME scheduled_density_pipeline
        COMMAND test_scheduled_density_pipeline)

    add_executable(test_scheduled_consumer_pump
        tests/test_scheduled_consumer_pump.cpp)
    target_link_libraries(test_scheduled_consumer_pump PRIVATE kinetic_contract)
    target_compile_options(test_scheduled_consumer_pump PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME scheduled_consumer_pump COMMAND test_scheduled_consumer_pump)

    add_executable(test_latency_histogram tests/test_latency_histogram.cpp)
    target_link_libraries(test_latency_histogram PRIVATE kinetic_contract)
    target_compile_options(test_latency_histogram PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME latency_histogram COMMAND test_latency_histogram)

    add_executable(test_fault_injection tests/test_fault_injection.cpp)
    target_link_libraries(test_fault_injection PRIVATE kinetic_contract)
    target_compile_options(test_fault_injection PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME fault_injection COMMAND test_fault_injection)

    add_executable(test_replay_harness tests/test_replay_harness.cpp)
    target_link_libraries(test_replay_harness PRIVATE kinetic_contract)
    target_compile_options(test_replay_harness PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME replay_harness COMMAND test_replay_harness)

    add_executable(test_replay_trace tests/test_replay_trace.cpp)
    target_link_libraries(test_replay_trace PRIVATE kinetic_contract)
    target_compile_options(test_replay_trace PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME replay_trace COMMAND test_replay_trace)

    add_executable(test_snapshot_seed_replay tests/test_snapshot_seed_replay.cpp)
    target_link_libraries(test_snapshot_seed_replay PRIVATE kinetic_contract)
    target_compile_options(test_snapshot_seed_replay PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME snapshot_seed_replay COMMAND test_snapshot_seed_replay)

    add_executable(test_state_vector tests/test_state_vector.cpp)
    target_link_libraries(test_state_vector PRIVATE kinetic_contract)
    target_compile_options(test_state_vector PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME state_vector COMMAND test_state_vector)

    add_executable(test_consumer_pump tests/test_consumer_pump.cpp)
    target_link_libraries(test_consumer_pump PRIVATE kinetic_contract)
    target_compile_options(test_consumer_pump PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME consumer_pump COMMAND test_consumer_pump)

    add_executable(test_ipc_abi tests/test_ipc_abi.cpp)
    target_link_libraries(test_ipc_abi PRIVATE kinetic_contract)
    target_compile_options(test_ipc_abi PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME ipc_abi COMMAND test_ipc_abi)

    add_executable(test_consumer_metrics tests/test_consumer_metrics.cpp)
    target_link_libraries(test_consumer_metrics PRIVATE kinetic_contract)
    target_compile_options(test_consumer_metrics PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME consumer_metrics COMMAND test_consumer_metrics)

    add_executable(test_thread_affinity tests/test_thread_affinity.cpp)
    target_link_libraries(test_thread_affinity PRIVATE kinetic_contract)
    target_compile_options(test_thread_affinity PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME thread_affinity COMMAND test_thread_affinity)

    add_executable(test_latency_gate tests/test_latency_gate.cpp)
    target_link_libraries(test_latency_gate PRIVATE kinetic_contract)
    target_compile_options(test_latency_gate PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME latency_gate COMMAND test_latency_gate)

    add_executable(test_affinity_matrix tests/test_affinity_matrix.cpp)
    target_link_libraries(test_affinity_matrix PRIVATE kinetic_contract)
    target_compile_options(test_affinity_matrix PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME affinity_matrix COMMAND test_affinity_matrix)

    add_executable(test_latency_campaign tests/test_latency_campaign.cpp)
    target_link_libraries(test_latency_campaign PRIVATE kinetic_contract)
    target_compile_options(test_latency_campaign PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME latency_campaign COMMAND test_latency_campaign)

    add_executable(test_cpu_topology tests/test_cpu_topology.cpp)
    target_link_libraries(test_cpu_topology PRIVATE kinetic_contract)
    target_compile_options(test_cpu_topology PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME cpu_topology COMMAND test_cpu_topology)

    add_executable(test_clock_domain tests/test_clock_domain.cpp)
    target_link_libraries(test_clock_domain PRIVATE kinetic_contract)
    target_compile_options(test_clock_domain PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME clock_domain COMMAND test_clock_domain)

    add_executable(test_host_clock tests/test_host_clock.cpp)
    target_link_libraries(test_host_clock PRIVATE kinetic_contract)
    target_compile_options(test_host_clock PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME host_clock COMMAND test_host_clock)

    add_executable(test_clock_trace_collector
        tests/test_clock_trace_collector.cpp)
    target_link_libraries(test_clock_trace_collector PRIVATE kinetic_contract)
    target_compile_options(test_clock_trace_collector PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME clock_trace_collector COMMAND test_clock_trace_collector)

    add_executable(test_clock_calibration_session
        tests/test_clock_calibration_session.cpp)
    target_link_libraries(test_clock_calibration_session PRIVATE kinetic_contract)
    target_compile_options(test_clock_calibration_session PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME clock_calibration_session
        COMMAND test_clock_calibration_session)

    add_executable(test_clock_profile_publisher
        tests/test_clock_profile_publisher.cpp)
    target_link_libraries(test_clock_profile_publisher PRIVATE kinetic_contract)
    target_compile_options(test_clock_profile_publisher PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME clock_profile_publisher COMMAND test_clock_profile_publisher)

    add_executable(test_clock_profile_lease
        tests/test_clock_profile_lease.cpp)
    target_link_libraries(test_clock_profile_lease PRIVATE kinetic_contract)
    target_compile_options(test_clock_profile_lease PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME clock_profile_lease COMMAND test_clock_profile_lease)

    add_executable(test_leased_end_to_end_latency
        tests/test_leased_end_to_end_latency.cpp)
    target_link_libraries(test_leased_end_to_end_latency PRIVATE kinetic_contract)
    target_compile_options(test_leased_end_to_end_latency PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME leased_end_to_end_latency
        COMMAND test_leased_end_to_end_latency)

    add_executable(test_leased_profile_rotation
        tests/test_leased_profile_rotation.cpp)
    target_link_libraries(test_leased_profile_rotation PRIVATE kinetic_contract)
    target_compile_options(test_leased_profile_rotation PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME leased_profile_rotation COMMAND test_leased_profile_rotation)

    add_executable(test_clock_profile_refresh_scheduler
        tests/test_clock_profile_refresh_scheduler.cpp)
    target_link_libraries(test_clock_profile_refresh_scheduler PRIVATE kinetic_contract)
    target_compile_options(test_clock_profile_refresh_scheduler PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME clock_profile_refresh_scheduler
        COMMAND test_clock_profile_refresh_scheduler)

    add_executable(test_clock_calibration_profile
        tests/test_clock_calibration_profile.cpp)
    target_link_libraries(test_clock_calibration_profile PRIVATE kinetic_contract)
    target_compile_options(test_clock_calibration_profile PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME clock_calibration_profile
        COMMAND test_clock_calibration_profile)

    add_executable(test_clock_calibration_trace
        tests/test_clock_calibration_trace.cpp)
    target_link_libraries(test_clock_calibration_trace PRIVATE kinetic_contract)
    target_compile_options(test_clock_calibration_trace PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME clock_calibration_trace COMMAND test_clock_calibration_trace)

    add_executable(test_clock_calibration_report
        tests/test_clock_calibration_report.cpp)
    target_link_libraries(test_clock_calibration_report PRIVATE kinetic_contract)
    target_compile_options(test_clock_calibration_report PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME clock_calibration_report
        COMMAND test_clock_calibration_report)

    add_executable(test_clock_calibration_deployment
        tests/test_clock_calibration_deployment.cpp)
    target_link_libraries(test_clock_calibration_deployment PRIVATE kinetic_contract)
    target_compile_options(test_clock_calibration_deployment PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME clock_calibration_deployment
        COMMAND test_clock_calibration_deployment)

    add_executable(test_clock_calibration_trace_codec
        tests/test_clock_calibration_trace_codec.cpp)
    target_link_libraries(test_clock_calibration_trace_codec PRIVATE kinetic_contract)
    target_compile_options(test_clock_calibration_trace_codec PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME clock_calibration_trace_codec
        COMMAND test_clock_calibration_trace_codec)

    add_executable(test_clock_calibration_wire_replay
        tests/test_clock_calibration_wire_replay.cpp)
    target_link_libraries(test_clock_calibration_wire_replay PRIVATE kinetic_contract)
    target_compile_options(test_clock_calibration_wire_replay PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME clock_calibration_wire_replay
        COMMAND test_clock_calibration_wire_replay)

    add_executable(test_latency_campaign_runner
        tests/test_latency_campaign_runner.cpp)
    target_link_libraries(test_latency_campaign_runner PRIVATE kinetic_contract)
    target_compile_options(test_latency_campaign_runner PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME latency_campaign_runner COMMAND test_latency_campaign_runner)

    add_executable(test_end_to_end_latency_campaign
        tests/test_end_to_end_latency_campaign.cpp)
    target_link_libraries(test_end_to_end_latency_campaign PRIVATE kinetic_contract)
    target_compile_options(test_end_to_end_latency_campaign PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_test(NAME end_to_end_latency_campaign
        COMMAND test_end_to_end_latency_campaign)

    if(UNIX)
        add_executable(test_unix_datagram_signal_endpoint
            tests/test_unix_datagram_signal_endpoint.cpp)
        target_link_libraries(test_unix_datagram_signal_endpoint
            PRIVATE kinetic_contract)
        target_compile_options(test_unix_datagram_signal_endpoint PRIVATE
            -Wall -Wextra -Wpedantic -Wconversion -Wshadow
        )
        add_test(NAME unix_datagram_signal_endpoint
            COMMAND test_unix_datagram_signal_endpoint)

        add_executable(test_posix_signal_quarantine_archive
            tests/test_posix_signal_quarantine_archive.cpp)
        target_link_libraries(test_posix_signal_quarantine_archive
            PRIVATE kinetic_contract)
        target_compile_options(test_posix_signal_quarantine_archive PRIVATE
            -Wall -Wextra -Wpedantic -Wconversion -Wshadow
        )
        add_test(NAME posix_signal_quarantine_archive
            COMMAND test_posix_signal_quarantine_archive)

        add_executable(test_posix_signal_quarantine_archive_scanner
            tests/test_posix_signal_quarantine_archive_scanner.cpp)
        target_link_libraries(test_posix_signal_quarantine_archive_scanner
            PRIVATE kinetic_contract)
        target_compile_options(test_posix_signal_quarantine_archive_scanner
            PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
        add_test(NAME posix_signal_quarantine_archive_scanner
            COMMAND test_posix_signal_quarantine_archive_scanner)

        add_executable(test_signal_quarantine_offline_replay_integration
            tests/test_signal_quarantine_offline_replay_integration.cpp)
        target_link_libraries(
            test_signal_quarantine_offline_replay_integration
            PRIVATE kinetic_contract)
        target_compile_options(
            test_signal_quarantine_offline_replay_integration PRIVATE
            -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
        add_test(NAME signal_quarantine_offline_replay_integration
            COMMAND test_signal_quarantine_offline_replay_integration)

        add_executable(test_posix_signal_quarantine_offline_replay_bridge
            tests/test_posix_signal_quarantine_offline_replay_bridge.cpp)
        target_link_libraries(
            test_posix_signal_quarantine_offline_replay_bridge
            PRIVATE kinetic_contract)
        target_compile_options(
            test_posix_signal_quarantine_offline_replay_bridge PRIVATE
            -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
        add_test(NAME posix_signal_quarantine_offline_replay_bridge
            COMMAND test_posix_signal_quarantine_offline_replay_bridge)

        add_executable(test_posix_signal_quarantine_offline_transcript_archive
            tests/test_posix_signal_quarantine_offline_transcript_archive.cpp)
        target_link_libraries(
            test_posix_signal_quarantine_offline_transcript_archive
            PRIVATE kinetic_contract)
        target_compile_options(
            test_posix_signal_quarantine_offline_transcript_archive PRIVATE
            -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
        add_test(NAME posix_signal_quarantine_offline_transcript_archive
            COMMAND test_posix_signal_quarantine_offline_transcript_archive)

        add_executable(test_unix_datagram_signal_receiver
            tests/test_unix_datagram_signal_receiver.cpp)
        target_link_libraries(test_unix_datagram_signal_receiver
            PRIVATE kinetic_contract)
        target_compile_options(test_unix_datagram_signal_receiver PRIVATE
            -Wall -Wextra -Wpedantic -Wconversion -Wshadow
        )
        add_test(NAME unix_datagram_signal_receiver
            COMMAND test_unix_datagram_signal_receiver)

        add_executable(test_unix_datagram_signal_session_binding
            tests/test_unix_datagram_signal_session_binding.cpp)
        target_link_libraries(test_unix_datagram_signal_session_binding
            PRIVATE kinetic_contract)
        target_compile_options(test_unix_datagram_signal_session_binding PRIVATE
            -Wall -Wextra -Wpedantic -Wconversion -Wshadow
        )
        add_test(NAME unix_datagram_signal_session_binding
            COMMAND test_unix_datagram_signal_session_binding)

        add_executable(test_unix_datagram_signal_session_coordinator
            tests/test_unix_datagram_signal_session_coordinator.cpp)
        target_link_libraries(test_unix_datagram_signal_session_coordinator
            PRIVATE kinetic_contract)
        target_compile_options(
            test_unix_datagram_signal_session_coordinator PRIVATE
            -Wall -Wextra -Wpedantic -Wconversion -Wshadow
        )
        add_test(NAME unix_datagram_signal_session_coordinator
            COMMAND test_unix_datagram_signal_session_coordinator)

        add_executable(test_ipc_cross_process tests/test_ipc_cross_process.cpp)
        target_link_libraries(test_ipc_cross_process PRIVATE kinetic_contract)
        target_compile_options(test_ipc_cross_process PRIVATE
            -Wall -Wextra -Wpedantic -Wconversion -Wshadow
        )
        add_test(NAME ipc_cross_process COMMAND test_ipc_cross_process)
        set_tests_properties(ipc_cross_process PROPERTIES SKIP_RETURN_CODE 77)

        add_executable(test_named_shm_region tests/test_named_shm_region.cpp)
        target_link_libraries(test_named_shm_region PRIVATE kinetic_contract)
        target_compile_options(test_named_shm_region PRIVATE
            -Wall -Wextra -Wpedantic -Wconversion -Wshadow
        )
        add_test(NAME named_shm_region COMMAND test_named_shm_region)
        set_tests_properties(named_shm_region PROPERTIES SKIP_RETURN_CODE 77)
    endif()

    if(UNIX)
        add_executable(test_posix_shm_ring tests/test_posix_shm_ring.cpp)
        target_link_libraries(test_posix_shm_ring PRIVATE kinetic_contract)
        target_compile_options(test_posix_shm_ring PRIVATE
            -Wall -Wextra -Wpedantic -Wconversion -Wshadow
        )
        add_test(NAME posix_shm_ring COMMAND test_posix_shm_ring)
        set_tests_properties(posix_shm_ring PROPERTIES SKIP_RETURN_CODE 77)
    endif()
endif()

if(KINETIC_BUILD_BENCHMARKS)
    add_executable(bench_density bench/bench_density.cpp)
    target_link_libraries(bench_density PRIVATE kinetic_contract)
    target_compile_options(bench_density PRIVATE
        -O3 -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_executable(bench_conservative_density
        bench/bench_conservative_density.cpp)
    target_link_libraries(bench_conservative_density PRIVATE kinetic_contract)
    target_compile_options(bench_conservative_density PRIVATE
        -O3 -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_executable(bench_pipeline bench/bench_pipeline.cpp)
    target_link_libraries(bench_pipeline PRIVATE kinetic_contract)
    target_compile_options(bench_pipeline PRIVATE
        -O3 -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_executable(bench_pipeline_density_plan
        bench/bench_pipeline_density_plan.cpp)
    target_link_libraries(bench_pipeline_density_plan PRIVATE kinetic_contract)
    target_compile_options(bench_pipeline_density_plan PRIVATE
        -O3 -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_executable(bench_consumer bench/bench_consumer.cpp)
    target_link_libraries(bench_consumer PRIVATE kinetic_contract)
    target_compile_options(bench_consumer PRIVATE
        -O3 -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_executable(bench_scheduled_consumer
        bench/bench_scheduled_consumer.cpp)
    target_link_libraries(bench_scheduled_consumer PRIVATE kinetic_contract)
    target_compile_options(bench_scheduled_consumer PRIVATE
        -O3 -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_executable(bench_pde_runtime bench/bench_pde_runtime.cpp)
    target_link_libraries(bench_pde_runtime PRIVATE kinetic_contract)
    target_compile_options(bench_pde_runtime PRIVATE
        -O3 -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_executable(bench_stationary_ofi bench/bench_stationary_ofi.cpp)
    target_link_libraries(bench_stationary_ofi PRIVATE kinetic_contract)
    target_compile_options(bench_stationary_ofi PRIVATE
        -O3 -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_executable(bench_multi_horizon_ofi
        bench/bench_multi_horizon_ofi.cpp)
    target_link_libraries(bench_multi_horizon_ofi PRIVATE kinetic_contract)
    target_compile_options(bench_multi_horizon_ofi PRIVATE
        -O3 -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_executable(bench_multi_horizon_pressure
        bench/bench_multi_horizon_pressure.cpp)
    target_link_libraries(bench_multi_horizon_pressure PRIVATE kinetic_contract)
    target_compile_options(bench_multi_horizon_pressure PRIVATE
        -O3 -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_executable(bench_pressure_signal bench/bench_pressure_signal.cpp)
    target_link_libraries(bench_pressure_signal PRIVATE kinetic_contract)
    target_compile_options(bench_pressure_signal PRIVATE
        -O3 -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_executable(bench_signal_publication
        bench/bench_signal_publication.cpp)
    target_link_libraries(bench_signal_publication PRIVATE kinetic_contract)
    target_compile_options(bench_signal_publication PRIVATE
        -O3 -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_executable(bench_signal_delivery bench/bench_signal_delivery.cpp)
    target_link_libraries(bench_signal_delivery PRIVATE kinetic_contract)
    target_compile_options(bench_signal_delivery PRIVATE
        -O3 -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_executable(bench_signal_output_consumer
        bench/bench_signal_output_consumer.cpp)
    target_link_libraries(bench_signal_output_consumer PRIVATE kinetic_contract)
    target_compile_options(bench_signal_output_consumer PRIVATE
        -O3 -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_executable(bench_signal_wire bench/bench_signal_wire.cpp)
    target_link_libraries(bench_signal_wire PRIVATE kinetic_contract)
    target_compile_options(bench_signal_wire PRIVATE
        -O3 -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_executable(bench_signal_transport bench/bench_signal_transport.cpp)
    target_link_libraries(bench_signal_transport PRIVATE kinetic_contract)
    target_compile_options(bench_signal_transport PRIVATE
        -O3 -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    if(UNIX)
        add_executable(bench_unix_datagram_signal_transport
            bench/bench_unix_datagram_signal_transport.cpp)
        target_link_libraries(bench_unix_datagram_signal_transport
            PRIVATE kinetic_contract)
        target_compile_options(bench_unix_datagram_signal_transport PRIVATE
            -O3 -Wall -Wextra -Wpedantic -Wconversion -Wshadow
        )
    endif()
    add_executable(bench_latency_campaign bench/bench_latency_campaign.cpp)
    target_link_libraries(bench_latency_campaign PRIVATE kinetic_contract)
    target_compile_options(bench_latency_campaign PRIVATE
        -O3 -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_executable(bench_end_to_end_latency bench/bench_end_to_end_latency.cpp)
    target_link_libraries(bench_end_to_end_latency PRIVATE kinetic_contract)
    target_compile_options(bench_end_to_end_latency PRIVATE
        -O3 -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_executable(bench_clock_calibration_probe
        bench/bench_clock_calibration_probe.cpp)
    target_link_libraries(bench_clock_calibration_probe PRIVATE kinetic_contract)
    target_compile_options(bench_clock_calibration_probe PRIVATE
        -O3 -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
    add_executable(bench_clock_profile_publication
        bench/bench_clock_profile_publication.cpp)
    target_link_libraries(bench_clock_profile_publication PRIVATE kinetic_contract)
    target_compile_options(bench_clock_profile_publication PRIVATE
        -O3 -Wall -Wextra -Wpedantic -Wconversion -Wshadow
    )
endif()

if(KINETIC_ENABLE_AVX512 AND NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64|i.86)$")
    message(FATAL_ERROR "KINETIC_ENABLE_AVX512 requires an x86 target; this host cannot qualify that instruction set")
endif()
