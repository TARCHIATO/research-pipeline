cmake_minimum_required(VERSION 3.15)
project(low_latency_lob_engine VERSION 0.10.81 LANGUAGES CXX)

option(LOB_USE_NATIVE_ARCH
    "Enable native instruction selection for Release builds" ON)
option(LOB_WARNINGS_AS_ERRORS
    "Treat compiler warnings as errors for project targets" ON)

include(CTest)
include(GNUInstallDirs)
include(CheckIPOSupported)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

find_package(Threads REQUIRED)
find_package(Python3 COMPONENTS Interpreter REQUIRED)

check_ipo_supported(RESULT LOB_IPO_SUPPORTED OUTPUT LOB_IPO_ERROR)
if(LOB_IPO_SUPPORTED)
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
else()
    message(STATUS "Release LTO unavailable: ${LOB_IPO_ERROR}")
endif()

add_library(lob_build_options INTERFACE)
target_compile_features(lob_build_options INTERFACE cxx_std_20)
target_compile_options(lob_build_options INTERFACE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic>
    $<$<AND:$<CONFIG:Release>,$<CXX_COMPILER_ID:GNU,Clang,AppleClang>>:-fomit-frame-pointer;-funroll-loops>
)
if(LOB_WARNINGS_AS_ERRORS)
    target_compile_options(lob_build_options INTERFACE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Werror>)
endif()
if(LOB_USE_NATIVE_ARCH)
    target_compile_options(lob_build_options INTERFACE
        $<$<AND:$<CONFIG:Release>,$<CXX_COMPILER_ID:GNU,Clang>>:-march=native>
        $<$<AND:$<CONFIG:Release>,$<CXX_COMPILER_ID:AppleClang>>:-march=native>)
endif()

set(LOB_ENGINE_SOURCES
    src/io/MappedFile.cpp
    src/io/PcapReader.cpp
    src/net/SoupTcpRecoveryClient.cpp
    src/adapters/nasdaq/NasdaqItch50Adapter.cpp
    src/adapters/legacy/LegacySyntheticItchAdapter.cpp
    src/core/IngestionPipeline.cpp
    src/core/ChannelRebuildOwner.cpp
    src/core/CompleteFeedRebuildRunner.cpp
    src/core/SnapshotRecordCodec.cpp
    src/core/SnapshotEventCodec.cpp
    src/core/JournalEventCodec.cpp
    src/core/JournalBatchCodec.cpp
    src/core/JournalFile.cpp
    src/core/JournalSegmentCatalog.cpp
    src/core/SegmentCatalogAuthority.cpp
    src/core/SegmentedJournal.cpp
    src/core/SegmentedRestartAuthority.cpp
    src/core/SegmentedRuntimeHandoff.cpp
    src/core/SegmentedEventCommitter.cpp
    src/core/SegmentedArtifactCleanup.cpp
    src/core/SegmentedCatalogCompaction.cpp
    src/core/SegmentedReclamationExecutor.cpp
    src/core/SegmentedReclamationPlan.cpp
    src/core/PersistenceManifest.cpp
    src/core/NormalizedEventCommitter.cpp
    src/core/InterpretationExport.cpp
    src/core/InterpretationProtocol.cpp
    src/core/InterpretationConsumer.cpp
    src/core/InterpretationDelivery.cpp
    src/core/BoundedInterpretationDeliveryQueue.cpp
    src/core/StreamingInterpretationDeliveryQueue.cpp
    src/core/InterpretationDeliveryCodec.cpp
    src/core/InterpretationDeliveryFile.cpp
    src/core/SegmentedInterpretationDelivery.cpp
    src/core/InterpretationDeliverySegmentCatalog.cpp
    src/core/InterpretationDeliveryCatalogChain.cpp
    src/core/InterpretationDeliveryCatalogChainVerifier.cpp
    src/core/InterpretationDeliveryCatalogChainFileVerifier.cpp
    src/core/InterpretationDeliveryCatalogChainFile.cpp
    src/core/InterpretationDeliveryCatalogChainAuthority.cpp
    src/core/InterpretationDeliveryCatalogChainBootstrap.cpp
    src/core/InterpretationDeliveryCatalogChainRecovery.cpp
    src/core/InterpretationDeliveryCatalogChainRotation.cpp
    src/core/InterpretationDeliveryCatalogChainRotationTransaction.cpp
    src/core/InterpretationDeliveryCatalogEpochTransition.cpp
    src/core/InterpretationDeliveryCatalogEpochTransaction.cpp
    src/core/InterpretationDeliverySegmentAuthority.cpp
    src/core/InterpretationDeliverySegmentBootstrap.cpp
    src/core/InterpretationDeliverySegmentRecovery.cpp
    src/core/InterpretationDeliverySegmentRotation.cpp
    src/core/InterpretationDeliveryRotationPolicy.cpp
    src/core/AsyncInterpretationDeliveryFileSink.cpp
    src/core/InterpretationStreamDecoder.cpp
    src/core/InterpretationPublicationBridge.cpp
    src/core/InterpretationReplayHistory.cpp
    src/core/InterpretationReplayValidator.cpp
    src/core/InterpretationRecoveryStateMachine.cpp
    src/core/InterpretationReconnectPolicy.cpp
    src/net/UnixInterpretationTransport.cpp
    src/net/UnixInterpretationControlTransport.cpp
    src/net/UnixInterpretationReplayTransport.cpp
    src/net/UnixInterpretationRecoveryClient.cpp
    src/net/UnixInterpretationClientSupervisor.cpp
    src/core/PortableRuntimePersistence.cpp
    src/core/TransactionalRestart.cpp
    src/core/CompleteSnapshot.cpp
    src/core/UdpMulticastPublisher.cpp
    src/core/MmapAppendWriter.cpp
    src/core/MmapEventReader.cpp
    src/core/BookPublisher.cpp
    src/core/BookSnapshot.cpp
)

set(LOB_RUNTIME_SUPPORT_SOURCES
    src/app/Runtime.cpp
    src/app/RuntimeConfig.cpp
    src/net/MulticastReceiver.cpp
)

function(lob_configure_library target)
    target_include_directories(${target}
        PUBLIC
            $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
            $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    )
    target_link_libraries(${target} PUBLIC lob_build_options Threads::Threads)
    set_target_properties(${target} PROPERTIES POSITION_INDEPENDENT_CODE ON)
endfunction()

add_library(lob_engine_core STATIC ${LOB_ENGINE_SOURCES})
add_library(lob::engine ALIAS lob_engine_core)
lob_configure_library(lob_engine_core)

add_library(lob_simulator_support STATIC
    src/sim/PacketEncoder.cpp
    src/sim/Itch50Encoder.cpp
    src/sim/ScenarioDsl.cpp
    src/sim/ScenarioEmitter.cpp
    src/sim/ScenarioMutation.cpp
    src/sim/ScenarioPcap.cpp)
add_library(lob::simulator ALIAS lob_simulator_support)
lob_configure_library(lob_simulator_support)

add_library(lob_runtime_support STATIC ${LOB_RUNTIME_SUPPORT_SOURCES})
add_library(lob::runtime_support ALIAS lob_runtime_support)
lob_configure_library(lob_runtime_support)
target_link_libraries(lob_runtime_support PUBLIC lob::engine)

add_library(lob_interpretation_client_support STATIC
    src/app/InterpretationClientConfig.cpp
    src/app/InterpretationClientRuntime.cpp)
lob_configure_library(lob_interpretation_client_support)
target_link_libraries(lob_interpretation_client_support PUBLIC lob::engine)

# Profiling changes inline hot-path instrumentation and therefore requires one
# deliberate library variant. Normal tests still share lob_engine_core.
add_library(lob_engine_latency_profile STATIC ${LOB_ENGINE_SOURCES})
lob_configure_library(lob_engine_latency_profile)
target_compile_definitions(lob_engine_latency_profile
    PRIVATE LOB_ENABLE_LATENCY_PROFILING)

add_library(lob_engine_method_profile STATIC ${LOB_ENGINE_SOURCES})
lob_configure_library(lob_engine_method_profile)
target_compile_definitions(lob_engine_method_profile
    PRIVATE METHOD_PROFILE_ENABLED LOB_ENABLE_LATENCY_PROFILING)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(lob_engine_method_profile PRIVATE
        -O2 -g -fno-omit-frame-pointer -fno-lto)
    set_target_properties(lob_engine_method_profile PROPERTIES
        INTERPROCEDURAL_OPTIMIZATION FALSE)
endif()

function(lob_add_engine_executable target source)
    add_executable(${target} ${source})
    target_link_libraries(${target} PRIVATE lob::engine)
endfunction()

add_executable(lob-engine src/main.cpp)
target_link_libraries(lob-engine PRIVATE lob::runtime_support)

add_executable(lob-live src/app/live_main.cpp)
target_link_libraries(lob-live PRIVATE lob::runtime_support)

add_executable(lob-replay src/app/replay_main.cpp)
target_link_libraries(lob-replay PRIVATE lob::runtime_support)

add_executable(lob-sim src/app/sim_main.cpp)
target_link_libraries(lob-sim PRIVATE lob::simulator)

add_executable(lob-interpretation-client
    src/app/interpretation_client_main.cpp)
target_link_libraries(lob-interpretation-client
    PRIVATE lob_interpretation_client_support)

lob_add_engine_executable(lob-storage-qualify
    tools/storage_power_loss_qualification.cpp)

lob_add_engine_executable(hft_benchmark tests/hft_benchmark.cpp)
lob_add_engine_executable(interpretation_export_benchmark
    tests/interpretation_export_benchmark.cpp)
lob_add_engine_executable(stress_test tests/stress_test.cpp)
lob_add_engine_executable(test_io tests/test_pcap_reader.cpp)
lob_add_engine_executable(test_pcap_validation tests/test_pcap_validation.cpp)
lob_add_engine_executable(test_lob_engine tests/test_lob_engine.cpp)
lob_add_engine_executable(test_pipeline tests/test_ingestion_layer.cpp)
lob_add_engine_executable(test_reliability tests/test_reliability.cpp)
lob_add_engine_executable(test_professional_features tests/test_professional_features.cpp)
lob_add_engine_executable(test_smoke tests/smoke_test.cpp)
lob_add_engine_executable(test_engine_apply tests/test_engine_apply.cpp)
lob_add_engine_executable(test_legacy_adapter tests/test_legacy_adapter.cpp)
lob_add_engine_executable(test_nasdaq_itch50_adapter tests/test_nasdaq_itch50_adapter.cpp)
lob_add_engine_executable(test_nasdaq_itch50_admin tests/test_nasdaq_itch50_admin.cpp)
lob_add_engine_executable(test_nasdaq_itch50_auction tests/test_nasdaq_itch50_auction.cpp)
lob_add_engine_executable(test_nasdaq_itch50_orders tests/test_nasdaq_itch50_orders.cpp)
lob_add_engine_executable(test_nasdaq_itch50_trades tests/test_nasdaq_itch50_trades.cpp)
lob_add_engine_executable(test_nasdaq_pipeline tests/test_nasdaq_pipeline.cpp)
add_executable(test_packet_encoder tests/test_packet_encoder.cpp)
target_link_libraries(test_packet_encoder PRIVATE lob::simulator)
add_executable(test_itch50_encoder tests/test_itch50_encoder.cpp)
target_link_libraries(test_itch50_encoder PRIVATE lob::simulator lob::engine)
add_executable(test_scenario_dsl tests/test_scenario_dsl.cpp)
target_link_libraries(test_scenario_dsl PRIVATE lob::simulator)
add_executable(test_scenario_pcap tests/test_scenario_pcap.cpp)
target_link_libraries(test_scenario_pcap PRIVATE lob::simulator lob::engine)
add_executable(test_scenario_emitter tests/test_scenario_emitter.cpp)
target_link_libraries(test_scenario_emitter PRIVATE lob::simulator)
add_executable(test_scenario_mutation tests/test_scenario_mutation.cpp)
target_link_libraries(test_scenario_mutation PRIVATE lob::simulator)
add_executable(test_phase2_end_to_end tests/test_phase2_end_to_end.cpp)
target_link_libraries(test_phase2_end_to_end PRIVATE lob::simulator lob::engine)
add_executable(test_portable_runtime_cycle
    tests/test_portable_runtime_cycle.cpp)
target_link_libraries(test_portable_runtime_cycle
    PRIVATE lob::simulator lob::runtime_support)
lob_add_engine_executable(test_correctness tests/test_correctness.cpp)
lob_add_engine_executable(performance_benchmark tests/performance_benchmark.cpp)
lob_add_engine_executable(performance_capture tools/performance_capture.cpp)

add_executable(test_stable_vector tests/test_stable_vector.cpp)
target_link_libraries(test_stable_vector PRIVATE lob_build_options)
target_include_directories(test_stable_vector PRIVATE include)

add_executable(test_order_map tests/test_order_map.cpp)
target_link_libraries(test_order_map PRIVATE lob_build_options)
target_include_directories(test_order_map PRIVATE include)

add_executable(test_bounded_hash_map tests/test_bounded_hash_map.cpp)
target_link_libraries(test_bounded_hash_map PRIVATE lob_build_options)
target_include_directories(test_bounded_hash_map PRIVATE include)

add_executable(test_session_sequence tests/test_session_sequence.cpp)
target_link_libraries(test_session_sequence PRIVATE lob_build_options)
target_include_directories(test_session_sequence PRIVATE include)

add_executable(test_session_identity_guard
    tests/test_session_identity_guard.cpp)
target_link_libraries(test_session_identity_guard PRIVATE lob_build_options)
target_include_directories(test_session_identity_guard PRIVATE include)

add_executable(test_channel_rebuild_coordinator
    tests/test_channel_rebuild_coordinator.cpp)
target_link_libraries(test_channel_rebuild_coordinator PRIVATE lob_build_options)
target_include_directories(test_channel_rebuild_coordinator PRIVATE include)

add_executable(test_channel_rebuild_owner
    tests/test_channel_rebuild_owner.cpp)
target_link_libraries(test_channel_rebuild_owner
    PRIVATE lob::simulator lob::engine)

add_executable(test_bounded_message_buffer tests/test_bounded_message_buffer.cpp)
target_link_libraries(test_bounded_message_buffer PRIVATE lob_build_options)
target_include_directories(test_bounded_message_buffer PRIVATE include)

add_executable(test_recovery_retry_scheduler
    tests/test_recovery_retry_scheduler.cpp)
target_link_libraries(test_recovery_retry_scheduler PRIVATE lob_build_options)
target_include_directories(test_recovery_retry_scheduler PRIVATE include)

lob_add_engine_executable(test_state_consistency tests/test_state_consistency.cpp)
lob_add_engine_executable(test_state_digest tests/test_state_digest.cpp)
lob_add_engine_executable(test_auxiliary_state tests/test_auxiliary_state.cpp)
lob_add_engine_executable(test_order_attribution tests/test_order_attribution.cpp)
lob_add_engine_executable(test_match_registry tests/test_match_registry.cpp)
lob_add_engine_executable(test_state_restore tests/test_state_restore.cpp)
lob_add_engine_executable(test_snapshot_record_codec tests/test_snapshot_record_codec.cpp)
lob_add_engine_executable(test_snapshot_event_codec tests/test_snapshot_event_codec.cpp)
lob_add_engine_executable(test_journal_event_codec tests/test_journal_event_codec.cpp)
lob_add_engine_executable(test_journal_batch_codec tests/test_journal_batch_codec.cpp)
lob_add_engine_executable(test_journal_file tests/test_journal_file.cpp)
lob_add_engine_executable(test_transactional_restart tests/test_transactional_restart.cpp)
lob_add_engine_executable(test_segmented_transactional_restart
    tests/test_segmented_transactional_restart.cpp)
lob_add_engine_executable(test_segmented_rotation_failure_campaign
    tests/test_segmented_rotation_failure_campaign.cpp)
lob_add_engine_executable(test_segmented_compaction_failure_campaign
    tests/test_segmented_compaction_failure_campaign.cpp)
lob_add_engine_executable(test_segmented_reclamation_plan
    tests/test_segmented_reclamation_plan.cpp)
add_dependencies(test_segmented_reclamation_plan lob-storage-qualify)
target_compile_definitions(test_segmented_reclamation_plan PRIVATE
    LOB_STORAGE_QUALIFY_PATH="$<TARGET_FILE:lob-storage-qualify>")
add_executable(test_normalized_event_commit
    tests/test_normalized_event_commit.cpp)
target_link_libraries(test_normalized_event_commit
    PRIVATE lob::simulator lob::engine)
add_executable(test_interpretation_export
    tests/test_interpretation_export.cpp)
target_link_libraries(test_interpretation_export PRIVATE lob::engine)
add_executable(test_interpretation_protocol
    tests/test_interpretation_protocol.cpp)
target_link_libraries(test_interpretation_protocol PRIVATE lob::engine)
add_executable(test_interpretation_consumer
    tests/test_interpretation_consumer.cpp)
target_link_libraries(test_interpretation_consumer PRIVATE lob::engine)
add_executable(test_interpretation_delivery
    tests/test_interpretation_delivery.cpp)
target_link_libraries(test_interpretation_delivery PRIVATE lob::engine)
add_executable(test_bounded_interpretation_delivery_queue
    tests/test_bounded_interpretation_delivery_queue.cpp)
target_link_libraries(test_bounded_interpretation_delivery_queue
    PRIVATE lob::engine)
add_executable(test_streaming_interpretation_delivery_queue
    tests/test_streaming_interpretation_delivery_queue.cpp)
target_link_libraries(test_streaming_interpretation_delivery_queue
    PRIVATE lob::engine)
add_executable(test_interpretation_delivery_codec
    tests/test_interpretation_delivery_codec.cpp)
target_link_libraries(test_interpretation_delivery_codec PRIVATE lob::engine)
add_executable(test_interpretation_delivery_file
    tests/test_interpretation_delivery_file.cpp)
target_link_libraries(test_interpretation_delivery_file PRIVATE lob::engine)
add_executable(test_interpretation_delivery_io_failures
    tests/test_interpretation_delivery_io_failures.cpp)
target_link_libraries(test_interpretation_delivery_io_failures
    PRIVATE lob::engine)
add_executable(test_interpretation_delivery_crash_campaign
    tests/test_interpretation_delivery_crash_campaign.cpp)
target_link_libraries(test_interpretation_delivery_crash_campaign
    PRIVATE lob::engine)
add_executable(test_segmented_interpretation_delivery
    tests/test_segmented_interpretation_delivery.cpp)
target_link_libraries(test_segmented_interpretation_delivery
    PRIVATE lob::engine)
add_executable(test_interpretation_delivery_segment_catalog
    tests/test_interpretation_delivery_segment_catalog.cpp)
target_link_libraries(test_interpretation_delivery_segment_catalog
    PRIVATE lob::engine)
add_executable(test_interpretation_delivery_catalog_chain
    tests/test_interpretation_delivery_catalog_chain.cpp)
target_link_libraries(test_interpretation_delivery_catalog_chain
    PRIVATE lob::engine)
add_executable(test_interpretation_delivery_catalog_chain_verifier
    tests/test_interpretation_delivery_catalog_chain_verifier.cpp)
target_link_libraries(test_interpretation_delivery_catalog_chain_verifier
    PRIVATE lob::engine)
add_executable(test_interpretation_delivery_catalog_chain_file_verifier
    tests/test_interpretation_delivery_catalog_chain_file_verifier.cpp)
target_link_libraries(test_interpretation_delivery_catalog_chain_file_verifier
    PRIVATE lob::engine)
add_executable(test_interpretation_delivery_catalog_chain_file
    tests/test_interpretation_delivery_catalog_chain_file.cpp)
target_link_libraries(test_interpretation_delivery_catalog_chain_file
    PRIVATE lob::engine)
add_executable(test_interpretation_delivery_catalog_chain_failures
    tests/test_interpretation_delivery_catalog_chain_failures.cpp)
target_link_libraries(test_interpretation_delivery_catalog_chain_failures
    PRIVATE lob::engine)
add_executable(test_interpretation_delivery_catalog_chain_authority
    tests/test_interpretation_delivery_catalog_chain_authority.cpp)
target_link_libraries(test_interpretation_delivery_catalog_chain_authority
    PRIVATE lob::engine)
add_executable(test_interpretation_delivery_catalog_chain_bootstrap
    tests/test_interpretation_delivery_catalog_chain_bootstrap.cpp)
target_link_libraries(test_interpretation_delivery_catalog_chain_bootstrap
    PRIVATE lob::engine)
add_executable(test_interpretation_delivery_catalog_chain_bootstrap_failures
    tests/test_interpretation_delivery_catalog_chain_bootstrap_failures.cpp)
target_link_libraries(
    test_interpretation_delivery_catalog_chain_bootstrap_failures
    PRIVATE lob::engine)
add_executable(test_interpretation_delivery_catalog_chain_recovery
    tests/test_interpretation_delivery_catalog_chain_recovery.cpp)
target_link_libraries(test_interpretation_delivery_catalog_chain_recovery
    PRIVATE lob::engine)
add_executable(test_interpretation_delivery_catalog_chain_rotation
    tests/test_interpretation_delivery_catalog_chain_rotation.cpp)
target_link_libraries(test_interpretation_delivery_catalog_chain_rotation
    PRIVATE lob::engine)
add_executable(test_interpretation_delivery_catalog_chain_rotation_transaction
    tests/test_interpretation_delivery_catalog_chain_rotation_transaction.cpp)
target_link_libraries(
    test_interpretation_delivery_catalog_chain_rotation_transaction
    PRIVATE lob::engine)
add_executable(
    test_interpretation_delivery_catalog_chain_rotation_transaction_failures
    tests/test_interpretation_delivery_catalog_chain_rotation_transaction_failures.cpp)
target_link_libraries(
    test_interpretation_delivery_catalog_chain_rotation_transaction_failures
    PRIVATE lob::engine)
add_executable(test_interpretation_delivery_catalog_epoch_transition
    tests/test_interpretation_delivery_catalog_epoch_transition.cpp)
target_link_libraries(test_interpretation_delivery_catalog_epoch_transition
    PRIVATE lob::engine)
add_executable(test_interpretation_delivery_catalog_epoch_transaction
    tests/test_interpretation_delivery_catalog_epoch_transaction.cpp)
target_link_libraries(test_interpretation_delivery_catalog_epoch_transaction
    PRIVATE lob::engine)
add_executable(test_interpretation_delivery_catalog_epoch_transaction_failures
    tests/test_interpretation_delivery_catalog_epoch_transaction_failures.cpp)
target_link_libraries(
    test_interpretation_delivery_catalog_epoch_transaction_failures
    PRIVATE lob::engine)
add_executable(test_interpretation_delivery_segment_catalog_file
    tests/test_interpretation_delivery_segment_catalog_file.cpp)
target_link_libraries(test_interpretation_delivery_segment_catalog_file
    PRIVATE lob::engine)
add_executable(test_interpretation_delivery_catalog_failures
    tests/test_interpretation_delivery_catalog_failures.cpp)
target_link_libraries(test_interpretation_delivery_catalog_failures
    PRIVATE lob::engine)
add_executable(test_interpretation_delivery_segment_rotation
    tests/test_interpretation_delivery_segment_rotation.cpp)
target_link_libraries(test_interpretation_delivery_segment_rotation
    PRIVATE lob::engine)
add_executable(test_interpretation_delivery_segment_authority
    tests/test_interpretation_delivery_segment_authority.cpp)
target_link_libraries(test_interpretation_delivery_segment_authority
    PRIVATE lob::engine)
add_executable(test_interpretation_delivery_segment_bootstrap
    tests/test_interpretation_delivery_segment_bootstrap.cpp)
target_link_libraries(test_interpretation_delivery_segment_bootstrap
    PRIVATE lob::engine)
add_executable(test_interpretation_delivery_segment_recovery
    tests/test_interpretation_delivery_segment_recovery.cpp)
target_link_libraries(test_interpretation_delivery_segment_recovery
    PRIVATE lob::engine)
add_executable(test_interpretation_delivery_bootstrap_failures
    tests/test_interpretation_delivery_bootstrap_failures.cpp)
target_link_libraries(test_interpretation_delivery_bootstrap_failures
    PRIVATE lob::engine)
add_executable(test_interpretation_delivery_rotation_failures
    tests/test_interpretation_delivery_rotation_failures.cpp)
target_link_libraries(test_interpretation_delivery_rotation_failures
    PRIVATE lob::engine)
add_executable(test_interpretation_delivery_rotation_policy
    tests/test_interpretation_delivery_rotation_policy.cpp)
target_link_libraries(test_interpretation_delivery_rotation_policy
    PRIVATE lob::engine)
add_executable(test_async_interpretation_delivery_file_sink
    tests/test_async_interpretation_delivery_file_sink.cpp)
target_link_libraries(test_async_interpretation_delivery_file_sink
    PRIVATE lob::engine)
add_executable(test_async_interpretation_delivery_catalog_chain_rotation
    tests/test_async_interpretation_delivery_catalog_chain_rotation.cpp)
target_link_libraries(
    test_async_interpretation_delivery_catalog_chain_rotation
    PRIVATE lob::engine)
add_executable(
    test_async_interpretation_delivery_catalog_chain_rotation_failures
    tests/test_async_interpretation_delivery_catalog_chain_rotation_failures.cpp)
target_link_libraries(
    test_async_interpretation_delivery_catalog_chain_rotation_failures
    PRIVATE lob::engine)
add_executable(test_async_interpretation_delivery_rotation_failures
    tests/test_async_interpretation_delivery_rotation_failures.cpp)
target_link_libraries(test_async_interpretation_delivery_rotation_failures
    PRIVATE lob::engine)
add_executable(test_interpretation_transport
    tests/test_interpretation_transport.cpp)
target_link_libraries(test_interpretation_transport PRIVATE lob::engine)
add_executable(test_interpretation_publication_bridge
    tests/test_interpretation_publication_bridge.cpp)
target_link_libraries(test_interpretation_publication_bridge PRIVATE lob::engine)
add_executable(test_interpretation_control_transport
    tests/test_interpretation_control_transport.cpp)
target_link_libraries(test_interpretation_control_transport PRIVATE lob::engine)
add_executable(test_interpretation_replay_history
    tests/test_interpretation_replay_history.cpp)
target_link_libraries(test_interpretation_replay_history PRIVATE lob::engine)
add_executable(test_interpretation_replay_transport
    tests/test_interpretation_replay_transport.cpp)
target_link_libraries(test_interpretation_replay_transport PRIVATE lob::engine)
add_executable(test_interpretation_replay_validator
    tests/test_interpretation_replay_validator.cpp)
target_link_libraries(test_interpretation_replay_validator PRIVATE lob::engine)
add_executable(test_interpretation_recovery_state_machine
    tests/test_interpretation_recovery_state_machine.cpp)
target_link_libraries(test_interpretation_recovery_state_machine PRIVATE lob::engine)
add_executable(test_interpretation_recovery_client
    tests/test_interpretation_recovery_client.cpp)
target_link_libraries(test_interpretation_recovery_client PRIVATE lob::engine)
add_executable(test_interpretation_reconnect_policy
    tests/test_interpretation_reconnect_policy.cpp)
target_link_libraries(test_interpretation_reconnect_policy PRIVATE lob::engine)
add_executable(test_interpretation_client_supervisor
    tests/test_interpretation_client_supervisor.cpp)
target_link_libraries(test_interpretation_client_supervisor PRIVATE lob::engine)
add_executable(test_interpretation_client_config
    tests/test_interpretation_client_config.cpp)
target_link_libraries(test_interpretation_client_config
    PRIVATE lob_interpretation_client_support)
add_executable(test_interpretation_client_chained_delivery
    tests/test_interpretation_client_chained_delivery.cpp)
target_link_libraries(test_interpretation_client_chained_delivery
    PRIVATE lob_interpretation_client_support)
add_executable(test_interpretation_client_rotation_failure_campaign
    tests/test_interpretation_client_rotation_failure_campaign.cpp)
target_link_libraries(test_interpretation_client_rotation_failure_campaign
    PRIVATE lob_interpretation_client_support)
add_executable(test_interpretation_client_chained_rotation_failure_campaign
    tests/test_interpretation_client_chained_rotation_failure_campaign.cpp)
target_link_libraries(
    test_interpretation_client_chained_rotation_failure_campaign
    PRIVATE lob_interpretation_client_support)
add_executable(test_interpretation_client_operability
    tests/test_interpretation_client_operability.cpp)
target_link_libraries(test_interpretation_client_operability
    PRIVATE lob_interpretation_client_support)
lob_add_engine_executable(deterministic_replay_probe
    tests/deterministic_replay_probe.cpp)
lob_add_engine_executable(test_portable_runtime_persistence
    tests/test_portable_runtime_persistence.cpp)
lob_add_engine_executable(test_persistence_crash_campaign
    tests/test_persistence_crash_campaign.cpp)
lob_add_engine_executable(test_persistence_io_failures
    tests/test_persistence_io_failures.cpp)
lob_add_engine_executable(test_persistence_manifest
    tests/test_persistence_manifest.cpp)
lob_add_engine_executable(test_manifest_failure_campaign
    tests/test_manifest_failure_campaign.cpp)
lob_add_engine_executable(test_journal_segment_catalog
    tests/test_journal_segment_catalog.cpp)
lob_add_engine_executable(test_journal_segment_catalog_failures
    tests/test_journal_segment_catalog_failures.cpp)
lob_add_engine_executable(test_segment_catalog_authority
    tests/test_segment_catalog_authority.cpp)
lob_add_engine_executable(test_segmented_journal
    tests/test_segmented_journal.cpp)

add_executable(test_domain_types tests/test_domain_types.cpp)
target_link_libraries(test_domain_types PRIVATE lob_build_options)
target_include_directories(test_domain_types PRIVATE include)

add_executable(test_portable_binary tests/test_portable_binary.cpp)
target_link_libraries(test_portable_binary PRIVATE lob_build_options)
target_include_directories(test_portable_binary PRIVATE include)

add_executable(test_normalized_events tests/test_normalized_events.cpp)
target_link_libraries(test_normalized_events PRIVATE lob_build_options)
target_include_directories(test_normalized_events PRIVATE include)

add_executable(test_itch50_wire tests/test_itch50_wire.cpp)
target_link_libraries(test_itch50_wire PRIVATE lob_build_options)
target_include_directories(test_itch50_wire PRIVATE include)

add_executable(test_mold_udp64 tests/test_mold_udp64.cpp)
target_link_libraries(test_mold_udp64 PRIVATE lob_build_options)
target_include_directories(test_mold_udp64 PRIVATE include)

add_executable(test_network_frames tests/test_network_frames.cpp)
target_link_libraries(test_network_frames PRIVATE lob_build_options)
target_include_directories(test_network_frames PRIVATE include)

add_executable(test_runtime_config tests/test_runtime_config.cpp)
target_link_libraries(test_runtime_config PRIVATE lob::runtime_support)

add_executable(latency_profile tools/latency_profile.cpp)
target_link_libraries(latency_profile PRIVATE lob_engine_latency_profile)
target_compile_definitions(latency_profile PRIVATE LOB_ENABLE_LATENCY_PROFILING)

add_executable(method_profile_runtime tools/latency_profile.cpp)
target_link_libraries(method_profile_runtime PRIVATE lob_engine_method_profile)
target_compile_definitions(method_profile_runtime PRIVATE
    METHOD_PROFILE_ENABLED LOB_ENABLE_LATENCY_PROFILING)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(method_profile_runtime PRIVATE
        -O2 -g -fno-omit-frame-pointer -fno-lto)
    set_target_properties(method_profile_runtime PROPERTIES
        INTERPROCEDURAL_OPTIMIZATION FALSE)
endif()

set(LOB_TEST_TARGETS
    stress_test test_io test_pcap_validation test_lob_engine test_pipeline test_reliability
    test_professional_features test_smoke test_stable_vector test_order_map
    test_bounded_hash_map test_bounded_message_buffer test_session_identity_guard
    test_channel_rebuild_coordinator
    test_channel_rebuild_owner
    test_recovery_retry_scheduler
    test_state_consistency test_state_digest test_auxiliary_state
    test_order_attribution test_match_registry test_state_restore
    test_snapshot_record_codec test_domain_types
    test_snapshot_event_codec
    test_journal_event_codec
    test_journal_batch_codec
    test_journal_file
    test_transactional_restart
    test_segmented_transactional_restart
    test_segmented_compaction_failure_campaign
    test_segmented_reclamation_plan
    test_normalized_event_commit
    test_portable_runtime_persistence
    test_persistence_crash_campaign
    test_persistence_io_failures
    test_persistence_manifest
    test_manifest_failure_campaign
    test_journal_segment_catalog
    test_journal_segment_catalog_failures
    test_segment_catalog_authority
    test_segmented_journal
    test_interpretation_protocol
    test_interpretation_consumer
    test_interpretation_delivery
    test_bounded_interpretation_delivery_queue
    test_interpretation_delivery_codec
    test_interpretation_delivery_catalog_chain
    test_interpretation_delivery_catalog_chain_verifier
    test_interpretation_delivery_catalog_chain_file_verifier
    test_interpretation_delivery_catalog_chain_file
    test_interpretation_delivery_catalog_chain_failures
    test_interpretation_delivery_catalog_chain_authority
    test_interpretation_delivery_catalog_chain_bootstrap
    test_interpretation_delivery_catalog_chain_bootstrap_failures
    test_interpretation_delivery_catalog_chain_recovery
    test_interpretation_delivery_catalog_chain_rotation
    test_interpretation_delivery_catalog_chain_rotation_transaction
    test_interpretation_delivery_catalog_chain_rotation_transaction_failures
    test_interpretation_delivery_catalog_epoch_transition
    test_interpretation_delivery_catalog_epoch_transaction
    test_interpretation_delivery_catalog_epoch_transaction_failures
    test_interpretation_delivery_file
    test_interpretation_delivery_segment_bootstrap
    test_interpretation_delivery_segment_recovery
    test_interpretation_delivery_bootstrap_failures
    test_interpretation_delivery_rotation_policy
    test_async_interpretation_delivery_file_sink
    test_async_interpretation_delivery_catalog_chain_rotation
    test_async_interpretation_delivery_catalog_chain_rotation_failures
    test_async_interpretation_delivery_rotation_failures
    test_interpretation_transport
    test_interpretation_publication_bridge
    test_interpretation_control_transport
    test_interpretation_replay_history
    test_interpretation_replay_transport
    test_interpretation_replay_validator
    test_interpretation_recovery_state_machine
    test_interpretation_recovery_client
    test_interpretation_reconnect_policy
    test_interpretation_client_supervisor
    test_interpretation_client_config
    test_interpretation_client_chained_delivery
    test_interpretation_client_rotation_failure_campaign
    test_interpretation_client_chained_rotation_failure_campaign
    test_interpretation_client_operability
    deterministic_replay_probe
    test_portable_binary
    test_normalized_events test_itch50_wire test_mold_udp64 test_network_frames
    test_session_sequence
    test_engine_apply test_legacy_adapter
    test_nasdaq_itch50_adapter
    test_nasdaq_itch50_admin
    test_nasdaq_itch50_auction
    test_nasdaq_itch50_orders
    test_nasdaq_itch50_trades
    test_nasdaq_pipeline
    test_packet_encoder
    test_itch50_encoder
    test_scenario_dsl
    test_scenario_pcap
    test_scenario_emitter
    test_scenario_mutation
    test_phase2_end_to_end
    test_runtime_config test_correctness
)
foreach(target IN LISTS LOB_TEST_TARGETS)
    target_compile_options(${target} PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-UNDEBUG>)
endforeach()

set_target_properties(test_correctness PROPERTIES
    INTERPROCEDURAL_OPTIMIZATION FALSE)
target_compile_options(test_correctness PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-fno-lto>)

if(NOT APPLE AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    add_library(lob_engine_instrumented STATIC ${LOB_ENGINE_SOURCES})
    lob_configure_library(lob_engine_instrumented)
    target_compile_options(lob_engine_instrumented PRIVATE
        -finstrument-functions -fno-inline -g)
    set_target_properties(lob_engine_instrumented PROPERTIES
        INTERPROCEDURAL_OPTIMIZATION FALSE)
    add_executable(method_profile tools/method_profile.cpp)
    target_link_libraries(method_profile PRIVATE lob_engine_instrumented dl)
    target_compile_options(method_profile PRIVATE
        -finstrument-functions -fno-inline -g)
    target_link_options(method_profile PRIVATE -rdynamic)
    set_target_properties(method_profile PROPERTIES
        INTERPROCEDURAL_OPTIMIZATION FALSE)
elseif(APPLE)
    add_custom_target(method_profile
        COMMAND ${CMAKE_COMMAND} -E echo
            "macOS backend: python3 tools/method_profile_macos.py <valid-capture.pcap> decode"
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    )
endif()

if(BUILD_TESTING)
    set(TEST_CAPTURE "${CMAKE_CURRENT_BINARY_DIR}/test_capture.pcap")
    add_test(NAME reliability COMMAND test_reliability)
    add_test(NAME professional_features COMMAND test_professional_features)
    add_test(NAME lob_engine COMMAND test_lob_engine)
    add_test(NAME stress_engine COMMAND stress_test)
    add_test(NAME stable_vector COMMAND test_stable_vector)
    add_test(NAME order_map COMMAND test_order_map)
    add_test(NAME bounded_hash_map COMMAND test_bounded_hash_map)
    add_test(NAME session_sequence COMMAND test_session_sequence)
    add_test(NAME session_identity_guard COMMAND test_session_identity_guard)
    add_test(NAME channel_rebuild_coordinator COMMAND test_channel_rebuild_coordinator)
    add_test(NAME channel_rebuild_owner COMMAND test_channel_rebuild_owner)
    add_test(NAME bounded_message_buffer COMMAND test_bounded_message_buffer)
    add_test(NAME recovery_retry_scheduler COMMAND test_recovery_retry_scheduler)
    add_test(NAME state_consistency COMMAND test_state_consistency)
    add_test(NAME state_digest COMMAND test_state_digest)
    add_test(NAME auxiliary_state COMMAND test_auxiliary_state)
    add_test(NAME order_attribution COMMAND test_order_attribution)
    add_test(NAME match_registry COMMAND test_match_registry)
    add_test(NAME state_restore COMMAND test_state_restore)
    add_test(NAME snapshot_record_codec COMMAND test_snapshot_record_codec)
    add_test(NAME snapshot_event_codec COMMAND test_snapshot_event_codec)
    add_test(NAME journal_event_codec COMMAND test_journal_event_codec)
    add_test(NAME journal_batch_codec COMMAND test_journal_batch_codec)
    add_test(NAME journal_file COMMAND test_journal_file)
    add_test(NAME transactional_restart COMMAND test_transactional_restart)
    add_test(NAME segmented_transactional_restart
        COMMAND test_segmented_transactional_restart)
    add_test(NAME segmented_rotation_failure_campaign
        COMMAND test_segmented_rotation_failure_campaign)
    add_test(NAME segmented_compaction_failure_campaign
        COMMAND test_segmented_compaction_failure_campaign)
    add_test(NAME segmented_reclamation_plan
        COMMAND test_segmented_reclamation_plan)
    add_test(NAME normalized_event_commit COMMAND test_normalized_event_commit)
    add_test(NAME interpretation_export COMMAND test_interpretation_export)
    add_test(NAME interpretation_protocol COMMAND test_interpretation_protocol)
    add_test(NAME interpretation_consumer COMMAND test_interpretation_consumer)
    add_test(NAME interpretation_delivery COMMAND test_interpretation_delivery)
add_test(NAME bounded_interpretation_delivery_queue
    COMMAND test_bounded_interpretation_delivery_queue)
add_test(NAME streaming_interpretation_delivery_queue
    COMMAND test_streaming_interpretation_delivery_queue)
    add_test(NAME interpretation_delivery_codec
        COMMAND test_interpretation_delivery_codec)
add_test(NAME interpretation_delivery_file
    COMMAND test_interpretation_delivery_file)
add_test(NAME interpretation_delivery_io_failures
    COMMAND test_interpretation_delivery_io_failures)
add_test(NAME interpretation_delivery_crash_campaign
    COMMAND test_interpretation_delivery_crash_campaign)
add_test(NAME segmented_interpretation_delivery
    COMMAND test_segmented_interpretation_delivery)
add_test(NAME interpretation_delivery_segment_catalog
    COMMAND test_interpretation_delivery_segment_catalog)
add_test(NAME interpretation_delivery_catalog_chain
    COMMAND test_interpretation_delivery_catalog_chain)
add_test(NAME interpretation_delivery_catalog_chain_verifier
    COMMAND test_interpretation_delivery_catalog_chain_verifier)
add_test(NAME interpretation_delivery_catalog_chain_file_verifier
    COMMAND test_interpretation_delivery_catalog_chain_file_verifier)
add_test(NAME interpretation_delivery_catalog_chain_file
    COMMAND test_interpretation_delivery_catalog_chain_file)
add_test(NAME interpretation_delivery_catalog_chain_failures
    COMMAND test_interpretation_delivery_catalog_chain_failures)
add_test(NAME interpretation_delivery_catalog_chain_authority
    COMMAND test_interpretation_delivery_catalog_chain_authority)
add_test(NAME interpretation_delivery_catalog_chain_bootstrap
    COMMAND test_interpretation_delivery_catalog_chain_bootstrap)
add_test(NAME interpretation_delivery_catalog_chain_bootstrap_failures
    COMMAND test_interpretation_delivery_catalog_chain_bootstrap_failures)
add_test(NAME interpretation_delivery_catalog_chain_recovery
    COMMAND test_interpretation_delivery_catalog_chain_recovery)
add_test(NAME interpretation_delivery_catalog_chain_rotation
    COMMAND test_interpretation_delivery_catalog_chain_rotation)
add_test(NAME interpretation_delivery_catalog_chain_rotation_transaction
    COMMAND test_interpretation_delivery_catalog_chain_rotation_transaction)
add_test(
    NAME interpretation_delivery_catalog_chain_rotation_transaction_failures
    COMMAND
        test_interpretation_delivery_catalog_chain_rotation_transaction_failures)
add_test(NAME interpretation_delivery_catalog_epoch_transition
    COMMAND test_interpretation_delivery_catalog_epoch_transition)
add_test(NAME interpretation_delivery_catalog_epoch_transaction
    COMMAND test_interpretation_delivery_catalog_epoch_transaction)
add_test(NAME interpretation_delivery_catalog_epoch_transaction_failures
    COMMAND test_interpretation_delivery_catalog_epoch_transaction_failures)
add_test(NAME interpretation_delivery_segment_catalog_file
    COMMAND test_interpretation_delivery_segment_catalog_file)
add_test(NAME interpretation_delivery_catalog_failures
    COMMAND test_interpretation_delivery_catalog_failures)
add_test(NAME interpretation_delivery_segment_rotation
    COMMAND test_interpretation_delivery_segment_rotation)
add_test(NAME interpretation_delivery_segment_authority
    COMMAND test_interpretation_delivery_segment_authority)
add_test(NAME interpretation_delivery_segment_bootstrap
    COMMAND test_interpretation_delivery_segment_bootstrap)
add_test(NAME interpretation_delivery_segment_recovery
    COMMAND test_interpretation_delivery_segment_recovery)
add_test(NAME interpretation_delivery_bootstrap_failures
    COMMAND test_interpretation_delivery_bootstrap_failures)
add_test(NAME interpretation_delivery_rotation_failures
    COMMAND test_interpretation_delivery_rotation_failures)
add_test(NAME interpretation_delivery_rotation_policy
    COMMAND test_interpretation_delivery_rotation_policy)
add_test(NAME async_interpretation_delivery_file_sink
    COMMAND test_async_interpretation_delivery_file_sink)
add_test(NAME async_interpretation_delivery_catalog_chain_rotation
    COMMAND test_async_interpretation_delivery_catalog_chain_rotation)
add_test(
    NAME async_interpretation_delivery_catalog_chain_rotation_failures
    COMMAND test_async_interpretation_delivery_catalog_chain_rotation_failures)
    add_test(NAME async_interpretation_delivery_rotation_failures
        COMMAND test_async_interpretation_delivery_rotation_failures)
    add_test(NAME interpretation_transport COMMAND test_interpretation_transport)
    add_test(NAME interpretation_publication_bridge
        COMMAND test_interpretation_publication_bridge)
    add_test(NAME interpretation_control_transport
        COMMAND test_interpretation_control_transport)
    add_test(NAME interpretation_replay_history
        COMMAND test_interpretation_replay_history)
    add_test(NAME interpretation_replay_transport
        COMMAND test_interpretation_replay_transport)
    add_test(NAME interpretation_replay_validator
        COMMAND test_interpretation_replay_validator)
    add_test(NAME interpretation_recovery_state_machine
        COMMAND test_interpretation_recovery_state_machine)
    add_test(NAME interpretation_recovery_client
        COMMAND test_interpretation_recovery_client)
    add_test(NAME interpretation_reconnect_policy
        COMMAND test_interpretation_reconnect_policy)
    add_test(NAME interpretation_client_supervisor
        COMMAND test_interpretation_client_supervisor)
add_test(NAME interpretation_client_config
    COMMAND test_interpretation_client_config)
add_test(NAME interpretation_client_chained_delivery
    COMMAND test_interpretation_client_chained_delivery)
add_test(NAME interpretation_client_rotation_failure_campaign
        COMMAND test_interpretation_client_rotation_failure_campaign)
add_test(NAME interpretation_client_chained_rotation_failure_campaign
        COMMAND test_interpretation_client_chained_rotation_failure_campaign)
add_test(NAME interpretation_client_operability
        COMMAND test_interpretation_client_operability)
add_test(NAME deterministic_replay_probe COMMAND deterministic_replay_probe)
    add_test(NAME portable_runtime_persistence
        COMMAND test_portable_runtime_persistence)
    add_test(NAME persistence_crash_campaign
        COMMAND test_persistence_crash_campaign)
    add_test(NAME persistence_io_failures
        COMMAND test_persistence_io_failures)
    add_test(NAME persistence_manifest COMMAND test_persistence_manifest)
    add_test(NAME manifest_failure_campaign
        COMMAND test_manifest_failure_campaign)
    add_test(NAME journal_segment_catalog COMMAND test_journal_segment_catalog)
    add_test(NAME journal_segment_catalog_failures
        COMMAND test_journal_segment_catalog_failures)
    add_test(NAME segment_catalog_authority
        COMMAND test_segment_catalog_authority)
    add_test(NAME segmented_journal COMMAND test_segmented_journal)
    add_test(NAME domain_types COMMAND test_domain_types)
    add_test(NAME portable_binary COMMAND test_portable_binary)
    add_test(NAME normalized_events COMMAND test_normalized_events)
    add_test(NAME itch50_wire COMMAND test_itch50_wire)
    add_test(NAME mold_udp64 COMMAND test_mold_udp64)
    add_test(NAME network_frames COMMAND test_network_frames)
    add_test(NAME engine_apply COMMAND test_engine_apply)
    add_test(NAME legacy_adapter COMMAND test_legacy_adapter)
    add_test(NAME nasdaq_itch50_adapter COMMAND test_nasdaq_itch50_adapter)
    add_test(NAME nasdaq_itch50_admin COMMAND test_nasdaq_itch50_admin)
    add_test(NAME nasdaq_itch50_auction COMMAND test_nasdaq_itch50_auction)
    add_test(NAME nasdaq_itch50_orders COMMAND test_nasdaq_itch50_orders)
    add_test(NAME nasdaq_itch50_trades COMMAND test_nasdaq_itch50_trades)
    add_test(NAME nasdaq_pipeline COMMAND test_nasdaq_pipeline)
    add_test(NAME packet_encoder COMMAND test_packet_encoder)
    add_test(NAME itch50_encoder COMMAND test_itch50_encoder)
    add_test(NAME scenario_dsl COMMAND test_scenario_dsl)
    add_test(NAME scenario_pcap COMMAND test_scenario_pcap)
    add_test(NAME scenario_emitter COMMAND test_scenario_emitter)
    add_test(NAME scenario_mutation COMMAND test_scenario_mutation)
    add_test(NAME phase2_end_to_end COMMAND test_phase2_end_to_end)
    add_test(NAME portable_runtime_cycle COMMAND test_portable_runtime_cycle)
    add_test(NAME runtime_config COMMAND test_runtime_config)
    add_test(NAME correctness COMMAND test_correctness)
    add_test(NAME generate_test_capture
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/gen_test_pcap.py
                --output ${TEST_CAPTURE})
    add_test(NAME pcap_reader COMMAND test_io ${TEST_CAPTURE})
    add_test(NAME pcap_validation COMMAND test_pcap_validation)
    add_test(NAME ingestion_pipeline COMMAND test_pipeline ${TEST_CAPTURE})
    add_test(NAME smoke_pipeline COMMAND test_smoke ${TEST_CAPTURE})
    add_test(NAME lob_engine_usage
        COMMAND ${CMAKE_COMMAND}
            -DPROGRAM=$<TARGET_FILE:lob-engine>
            -DEXPECTED=Usage:\ lob-engine
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/assert_cli_usage.cmake)
    add_test(NAME lob_live_usage
        COMMAND ${CMAKE_COMMAND}
            -DPROGRAM=$<TARGET_FILE:lob-live>
            -DEXPECTED=Usage:\ lob-live
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/assert_cli_usage.cmake)
    add_test(NAME lob_replay_usage
        COMMAND ${CMAKE_COMMAND}
            -DPROGRAM=$<TARGET_FILE:lob-replay>
            -DEXPECTED=Usage:\ lob-replay
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/assert_cli_usage.cmake)
    add_test(NAME lob_sim_usage
        COMMAND ${CMAKE_COMMAND}
            -DPROGRAM=$<TARGET_FILE:lob-sim>
            -DEXPECTED=Usage:\ lob-sim
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/assert_cli_usage.cmake)
    add_test(NAME lob_interpretation_client_usage
        COMMAND ${CMAKE_COMMAND}
            -DPROGRAM=$<TARGET_FILE:lob-interpretation-client>
            -DEXPECTED=Usage:\ lob-interpretation-client
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/assert_cli_usage.cmake)
    add_test(NAME lob_live_rejects_replay_config
        COMMAND ${CMAKE_COMMAND}
            -DPROGRAM=$<TARGET_FILE:lob-live>
            -DARGUMENT=${CMAKE_CURRENT_SOURCE_DIR}/config/replay.example.conf
            -DEXPECTED=requires\ engine.mode
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/assert_cli_usage.cmake)
    add_test(NAME lob_replay_rejects_live_config
        COMMAND ${CMAKE_COMMAND}
            -DPROGRAM=$<TARGET_FILE:lob-replay>
            -DARGUMENT=${CMAKE_CURRENT_SOURCE_DIR}/config/engine.example.conf
            -DEXPECTED=requires\ engine.mode
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/assert_cli_usage.cmake)
    set_tests_properties(pcap_reader ingestion_pipeline smoke_pipeline
        PROPERTIES DEPENDS generate_test_capture
                   WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
endif()

install(TARGETS lob-engine lob-live lob-replay lob-sim
        lob-interpretation-client
        hft_benchmark performance_benchmark
        performance_capture latency_profile
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(FILES README.md DESTINATION ${CMAKE_INSTALL_DOCDIR})
install(DIRECTORY docs/ DESTINATION ${CMAKE_INSTALL_DOCDIR})
install(FILES config/engine.example.conf config/replay.example.conf
              config/simulator.example.dsl config/simulator.load.example.dsl
              config/interpretation-client.example.conf
        DESTINATION ${CMAKE_INSTALL_SYSCONFDIR}/lob-engine)
if(NOT APPLE AND UNIX)
    install(FILES packaging/systemd/lob-engine.service
            DESTINATION ${CMAKE_INSTALL_LIBDIR}/systemd/system)
endif()

set(CPACK_PACKAGE_NAME "low-latency-lob-engine")
set(CPACK_PACKAGE_VENDOR "low-latency-lob-engine")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_GENERATOR "TGZ")
include(CPack)
