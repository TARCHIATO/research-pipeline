#include "app/InterpretationClientRuntime.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <string>
#include <system_error>
#include <thread>
#include <unistd.h>

#include "core/AsyncInterpretationDeliveryFileSink.h"
#include "core/InterpretationDeliveryCatalogChainBootstrap.h"
#include "core/InterpretationDeliveryCatalogChainRecovery.h"
#include "core/InterpretationDeliverySegmentBootstrap.h"
#include "core/InterpretationDeliverySegmentRecovery.h"
#include "core/InterpretationDeliveryRotationPolicy.h"
#include "net/UnixInterpretationClientSupervisor.h"

namespace app {
namespace {

constexpr std::uint64_t ns_per_ms = 1'000'000;

struct RuntimeEvidence final {
    const char* delivery_mode = "disabled";
    const char* startup_outcome = "not_configured";
    const char* terminal_reason = "running";
    const char* last_rotation_route = "none";
    const char* last_rotation_status = "none";
    std::uint64_t authority_generation = 0;
    std::uint64_t authority_epoch = 0;
    std::uint64_t authority_catalog_segments = 0;
    std::uint64_t standalone_rotations = 0;
    std::uint64_t within_epoch_rotations = 0;
    std::uint64_t epoch_transition_rotations = 0;
    int exit_code = 0;
    bool terminal = false;
};

std::uint64_t monotonic_now_ns() noexcept {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
}

void log_event(const char* level, const char* event,
               std::uint64_t generation = 0, int status = -1) {
    std::cerr << "{\"level\":\"" << level << "\",\"event\":\""
              << event << "\",\"generation\":" << generation;
    if (status >= 0) std::cerr << ",\"status\":" << status;
    std::cerr << "}\n";
}

bool write_metrics(const std::string& path,
                   const net::UnixInterpretationClientSupervisor* supervisor,
                   const core::interpretation::
                       InterpretationDeliveryRotationPolicy* rotation_policy,
                   const RuntimeEvidence& evidence) {
    if (path.empty()) return true;
    const auto temporary = path + ".tmp." + std::to_string(::getpid());
    bool complete = false;
    {
        std::ofstream output(temporary, std::ios::trunc);
        if (!output) return false;
        if (supervisor != nullptr) {
            supervisor->render_prometheus(output);
        } else {
            output << "# TYPE lob_interpretation_client_up gauge\n"
                   << "lob_interpretation_client_up 0\n"
                   << "# TYPE lob_interpretation_client_ready gauge\n"
                   << "lob_interpretation_client_ready 0\n";
        }
        const core::interpretation::DeliveryRotationPolicyStatus empty{};
        const auto& rotation =
            rotation_policy == nullptr ? empty : rotation_policy->status();
        output << "lob_interpretation_client_delivery_rotation_policy_enabled "
               << (rotation_policy == nullptr ||
                           rotation_policy->config().trigger_bytes == 0
                       ? 0 : 1)
               << '\n'
               << "lob_interpretation_client_delivery_rotation_policy_"
                  "evaluations_total "
               << rotation.evaluations << '\n'
               << "lob_interpretation_client_delivery_rotation_policy_"
                  "requests_total "
               << rotation.rotation_requests << '\n'
               << "lob_interpretation_client_delivery_rotation_policy_"
                  "successes_total "
               << rotation.rotations_succeeded << '\n'
               << "lob_interpretation_client_delivery_rotation_policy_"
                  "failures_total "
               << rotation.rotations_failed << '\n'
               << "lob_interpretation_client_delivery_rotation_policy_"
                  "transaction_deferrals_total "
               << rotation.transaction_deferrals << '\n'
               << "lob_interpretation_client_delivery_rotation_policy_"
                  "backoff_deferrals_total "
               << rotation.backoff_deferrals << '\n'
               << "# TYPE lob_interpretation_client_runtime_info gauge\n"
               << "lob_interpretation_client_runtime_info{delivery_mode=\""
               << evidence.delivery_mode << "\",startup_outcome=\""
               << evidence.startup_outcome << "\"} 1\n"
               << "# TYPE lob_interpretation_client_runtime_terminal gauge\n"
               << "lob_interpretation_client_runtime_terminal{reason=\""
               << evidence.terminal_reason << "\"} "
               << (evidence.terminal ? 1 : 0) << '\n'
               << "# TYPE lob_interpretation_client_runtime_exit_code gauge\n"
               << "lob_interpretation_client_runtime_exit_code "
               << evidence.exit_code << '\n'
               << "# TYPE lob_interpretation_client_delivery_authority_generation gauge\n"
               << "lob_interpretation_client_delivery_authority_generation "
               << evidence.authority_generation << '\n'
               << "# TYPE lob_interpretation_client_delivery_authority_epoch gauge\n"
               << "lob_interpretation_client_delivery_authority_epoch "
               << evidence.authority_epoch << '\n'
               << "# TYPE lob_interpretation_client_delivery_authority_catalog_segments gauge\n"
               << "lob_interpretation_client_delivery_authority_catalog_segments "
               << evidence.authority_catalog_segments << '\n'
               << "# TYPE lob_interpretation_client_delivery_rotation_routes_total counter\n"
               << "lob_interpretation_client_delivery_rotation_routes_total"
                  "{route=\"standalone\"} "
               << evidence.standalone_rotations << '\n'
               << "lob_interpretation_client_delivery_rotation_routes_total"
                  "{route=\"within_epoch\"} "
               << evidence.within_epoch_rotations << '\n'
               << "lob_interpretation_client_delivery_rotation_routes_total"
                  "{route=\"epoch_transition\"} "
               << evidence.epoch_transition_rotations << '\n'
               << "# TYPE lob_interpretation_client_delivery_rotation_last_result gauge\n"
               << "lob_interpretation_client_delivery_rotation_last_result"
                  "{route=\""
               << evidence.last_rotation_route << "\",status=\""
               << evidence.last_rotation_status << "\"} 1\n";
        output.flush();
        complete = static_cast<bool>(output);
    }
    if (!complete) {
        std::error_code cleanup_error;
        std::filesystem::remove(temporary, cleanup_error);
        return false;
    }
    std::error_code error;
    std::filesystem::rename(temporary, path, error);
    if (!error) return true;
    std::filesystem::remove(temporary, error);
    return false;
}

const char* rotation_status_name(
    core::interpretation::AsyncDeliveryRotationStatus status) noexcept {
    using Status = core::interpretation::AsyncDeliveryRotationStatus;
    switch (status) {
    case Status::Rotated: return "rotated";
    case Status::Unavailable: return "unavailable";
    case Status::AdmissionTimeout: return "admission_timeout";
    case Status::TransactionActive: return "transaction_active";
    case Status::ActiveSegmentEmpty: return "active_segment_empty";
    case Status::ConfigurationMismatch: return "configuration_mismatch";
    case Status::DrainFailed: return "drain_failed";
    case Status::StorageRotationFailed: return "storage_rotation_failed";
    case Status::SuccessorReopenFailed: return "successor_reopen_failed";
    case Status::CatalogCapacityExhausted:
        return "catalog_capacity_exhausted";
    }
    return "unknown";
}

int finish(
    const InterpretationClientConfig& config, RuntimeEvidence& evidence,
    int exit_code, const char* reason,
    const net::UnixInterpretationClientSupervisor* supervisor = nullptr,
    const core::interpretation::InterpretationDeliveryRotationPolicy*
        rotation_policy = nullptr) {
    evidence.terminal = true;
    evidence.terminal_reason = reason;
    evidence.exit_code = exit_code;
    if (write_metrics(
            config.prometheus_output_path, supervisor, rotation_policy,
            evidence))
        return exit_code;
    log_event("ERROR", "interpretation_client_metrics_write_failed");
    return 3;
}

net::UnixInterpretationClientSupervisor::Config supervisor_config(
    const InterpretationClientConfig& config,
    core::interpretation::InterpretationDeliverySink* delivery_sink) {
    net::UnixInterpretationClientSupervisor::Config result;
    result.client.data_path = config.data_socket_path;
    result.client.control_path = config.control_socket_path;
    result.client.replay_path = config.replay_socket_path;
    result.client.decoder.maximum_buffer_bytes =
        config.maximum_stream_buffer_bytes;
    result.client.decoder.consumer.require_snapshot_before_events =
        config.require_snapshot_before_events;
    result.client.decoder.consumer.maximum_replay_frames =
        config.maximum_replay_frames;
    result.client.decoder.consumer.maximum_replay_bytes =
        config.maximum_replay_bytes;
    result.client.decoder.delivery_sink = delivery_sink;
    result.client.maximum_replay_response_bytes =
        config.maximum_replay_response_bytes;
    result.client.request_timeout_ms = config.request_timeout_ms;
    result.reconnect.maximum_attempts = config.reconnect_maximum_attempts;
    result.reconnect.initial_backoff_ns =
        static_cast<std::uint64_t>(config.reconnect_initial_backoff_ms) *
        ns_per_ms;
    result.reconnect.maximum_backoff_ns =
        static_cast<std::uint64_t>(config.reconnect_maximum_backoff_ms) *
        ns_per_ms;
    result.reconnect.maximum_elapsed_ns =
        static_cast<std::uint64_t>(config.reconnect_maximum_elapsed_ms) *
        ns_per_ms;
    result.heartbeat_interval_ns =
        static_cast<std::uint64_t>(config.heartbeat_interval_ms) * ns_per_ms;
    result.heartbeat_timeout_ms = config.heartbeat_timeout_ms;
    return result;
}

core::interpretation::DeliveryFileSyncMode delivery_sync_mode(
    InterpretationClientFileSyncMode mode) {
    using Output = core::interpretation::DeliveryFileSyncMode;
    switch (mode) {
    case InterpretationClientFileSyncMode::None: return Output::None;
    case InterpretationClientFileSyncMode::Data: return Output::Data;
    case InterpretationClientFileSyncMode::Full: return Output::Full;
    }
    return Output::Data;
}

core::interpretation::AsyncInterpretationDeliveryFileSink::Config sink_config(
    const InterpretationClientConfig& config, const std::string& path,
    bool repair_incomplete_tail, std::uint64_t catalog_segments = 0,
    std::uint64_t catalog_capacity = 0) {
    core::interpretation::AsyncInterpretationDeliveryFileSink::Config result;
    result.path = path;
    result.queue.capacity = config.delivery_queue_capacity;
    result.queue.maximum_transaction_records =
        config.delivery_maximum_transaction_records;
    result.queue.producer_wait_ms = config.delivery_producer_wait_ms;
    result.file.record.maximum_record_bytes =
        config.delivery_maximum_record_bytes;
    result.file.maximum_file_bytes = config.delivery_maximum_file_bytes;
    result.file.maximum_transaction_records =
        config.delivery_maximum_transaction_records;
    result.sync_mode = delivery_sync_mode(config.delivery_sync_mode);
    result.repair_incomplete_tail = repair_incomplete_tail;
    result.idle_wait_ms = config.delivery_worker_idle_wait_ms;
    result.initial_segment_catalog_segments = catalog_segments;
    result.segment_catalog_capacity = catalog_capacity;
    return result;
}

core::interpretation::DeliverySegmentCatalogCodecLimits segment_limits(
    const InterpretationClientConfig& config) {
    core::interpretation::DeliverySegmentCatalogCodecLimits limits;
    limits.delivery.maximum_segments =
        config.delivery_segment_catalog_maximum_segments;
    limits.delivery.maximum_segment_bytes =
        config.delivery_maximum_file_bytes;
    limits.delivery.file.maximum_file_bytes =
        config.delivery_maximum_file_bytes;
    limits.delivery.file.record.maximum_record_bytes =
        config.delivery_maximum_record_bytes;
    limits.delivery.file.maximum_transaction_records =
        config.delivery_maximum_transaction_records;
    return limits;
}

core::interpretation::DeliveryCatalogChainVerificationLimits chain_limits(
    const InterpretationClientConfig& config) {
    core::interpretation::DeliveryCatalogChainVerificationLimits limits;
    limits.catalog = segment_limits(config);
    return limits;
}

bool retryable_rotation_failure(
    core::interpretation::AsyncDeliveryRotationStatus status) noexcept {
    using Status = core::interpretation::AsyncDeliveryRotationStatus;
    return status == Status::AdmissionTimeout ||
           status == Status::TransactionActive ||
           status == Status::ActiveSegmentEmpty;
}

}  // namespace

int run_interpretation_client(
    const InterpretationClientConfig& config,
    const InterpretationClientStopPredicate& stop_requested,
    const InterpretationClientRuntimeHooks& hooks) {
    RuntimeEvidence evidence;
    std::unique_ptr<core::interpretation::AsyncInterpretationDeliveryFileSink>
        delivery_sink;
    std::string delivery_path = config.delivery_file_path;
    const bool segmented = !config.delivery_segment_base_path.empty();
    const bool chained = !config.delivery_catalog_chain_path.empty();
    evidence.delivery_mode = chained ? "chained"
        : segmented ? "standalone_segmented"
        : !delivery_path.empty() ? "flat_file" : "disabled";
    std::uint64_t catalog_segments = 0;
    std::uint64_t catalog_capacity = 0;
    if (segmented) {
        const auto limits = segment_limits(config);
        catalog_capacity = core::interpretation::
            InterpretationDeliverySegmentCatalogCodec::maximum_segment_count(
                limits);
        if (chained) {
            const auto chained_limits = chain_limits(config);
            auto recovered = core::interpretation::
                InterpretationDeliveryCatalogChainRecovery::recover_primary(
                    config.delivery_segment_base_path,
                    config.delivery_catalog_base_path,
                    config.delivery_catalog_chain_path, chained_limits);
            if (recovered) {
                delivery_path = recovered.selection->active_segment_path;
                catalog_segments = recovered.selection->catalog_identities
                    .back().catalog.segments.size();
                evidence.startup_outcome = recovered.repaired()
                    ? "chain_repaired" : "chain_selected";
                evidence.authority_generation = recovered.selection->
                    chain_identity->chain.generation;
                evidence.authority_epoch = recovered.selection->
                    chain_identity->chain.active_epoch_index;
                evidence.authority_catalog_segments = catalog_segments;
                log_event("INFO", recovered.repaired()
                    ? "interpretation_client_delivery_chain_repaired"
                    : "interpretation_client_delivery_chain_selected",
                    evidence.authority_generation);
            } else if (recovered.status == core::interpretation::
                DeliveryCatalogChainRecoveryStatus::ChainRestoreFailed) {
                const auto initialized = core::interpretation::
                    InterpretationDeliveryCatalogChainBootstrap::initialize(
                        config.delivery_segment_base_path,
                        config.delivery_catalog_base_path,
                        config.delivery_catalog_chain_path,
                        config.delivery_catalog_chain_legacy_catalog_path,
                        config.delivery_catalog_chain_retention,
                        chained_limits);
                if (!initialized) {
                    evidence.startup_outcome = "chain_bootstrap_failed";
                    log_event(
                        "ERROR",
                        "interpretation_client_delivery_chain_bootstrap_failed",
                        0, static_cast<int>(initialized.status));
                    return finish(
                        config, evidence, 4, "chain_bootstrap_failed");
                }
                delivery_path = initialized.selection->active_segment_path;
                catalog_segments = initialized.selection->catalog_identities
                    .back().catalog.segments.size();
                evidence.startup_outcome =
                    initialized.status == core::interpretation::
                            DeliveryCatalogChainBootstrapStatus::Migrated
                        ? "chain_migrated" : "chain_initialized";
                evidence.authority_generation = initialized.selection->
                    chain_identity->chain.generation;
                evidence.authority_epoch = initialized.selection->
                    chain_identity->chain.active_epoch_index;
                evidence.authority_catalog_segments = catalog_segments;
                log_event(
                    "INFO",
                    initialized.status == core::interpretation::
                            DeliveryCatalogChainBootstrapStatus::Migrated
                        ? "interpretation_client_delivery_chain_migrated"
                        : "interpretation_client_delivery_chain_initialized",
                    evidence.authority_generation);
            } else {
                evidence.startup_outcome = "chain_recovery_failed";
                log_event("ERROR",
                          "interpretation_client_delivery_chain_recovery_failed",
                          0, static_cast<int>(recovered.status));
                return finish(
                    config, evidence, 4, "chain_recovery_failed");
            }
        } else {
            auto recovered = core::interpretation::
                InterpretationDeliverySegmentRecovery::recover_primary(
                    config.delivery_segment_base_path,
                    config.delivery_segment_catalog_path, limits);
            if (recovered) {
                delivery_path = recovered.selection->active_path;
                catalog_segments = recovered.selection->catalog_identity->
                    catalog.segments.size();
                evidence.startup_outcome = recovered.repaired()
                    ? "segment_repaired" : "segment_selected";
                evidence.authority_generation = recovered.selection->
                    catalog_identity->catalog.generation;
                evidence.authority_catalog_segments = catalog_segments;
                log_event("INFO", recovered.repaired()
                    ? "interpretation_client_delivery_segment_repaired"
                    : "interpretation_client_delivery_segment_selected",
                    evidence.authority_generation);
            } else if (recovered.status == core::interpretation::
                DeliverySegmentRecoveryStatus::CatalogRestoreFailed) {
                const auto initialized = core::interpretation::
                    InterpretationDeliverySegmentBootstrap::initialize(
                        config.delivery_segment_base_path,
                        config.delivery_segment_catalog_path,
                        config.delivery_segment_catalog_retention, limits);
                if (!initialized) {
                    evidence.startup_outcome = "segment_bootstrap_failed";
                    log_event("ERROR",
                              "interpretation_client_delivery_bootstrap_failed",
                              0, static_cast<int>(initialized.status));
                    return finish(
                        config, evidence, 4, "segment_bootstrap_failed");
                }
                delivery_path = initialized.active_path;
                catalog_segments =
                    initialized.catalog_identity->catalog.segments.size();
                evidence.startup_outcome = "segment_initialized";
                evidence.authority_generation = initialized.catalog_identity->
                    catalog.generation;
                evidence.authority_catalog_segments = catalog_segments;
                log_event(
                    "INFO",
                    "interpretation_client_delivery_segment_initialized",
                    evidence.authority_generation);
            } else {
                evidence.startup_outcome = "segment_recovery_failed";
                log_event("ERROR",
                          "interpretation_client_delivery_recovery_failed",
                          0, static_cast<int>(recovered.status));
                return finish(
                    config, evidence, 4, "segment_recovery_failed");
            }
        }
    }
    if (!delivery_path.empty()) {
        try {
            delivery_sink = std::make_unique<
                core::interpretation::AsyncInterpretationDeliveryFileSink>(
                    sink_config(
                        config, delivery_path,
                        segmented ? false
                                  : config.delivery_repair_incomplete_tail,
                        catalog_segments, catalog_capacity));
        } catch (...) {
            evidence.startup_outcome = "delivery_open_failed";
            log_event("ERROR", "interpretation_client_delivery_open_failed");
            return finish(config, evidence, 4, "delivery_open_failed");
        }
        if (delivery_sink->failed()) {
            evidence.startup_outcome = "delivery_open_failed";
            log_event("ERROR", "interpretation_client_delivery_open_failed");
            return finish(config, evidence, 4, "delivery_open_failed");
        }
        if (!segmented) evidence.startup_outcome = "delivery_opened";
    }
    net::UnixInterpretationClientSupervisor supervisor(
        supervisor_config(config, delivery_sink.get()));
    core::interpretation::InterpretationDeliveryRotationPolicy
        rotation_policy({
            config.delivery_segment_rotation_bytes,
            static_cast<std::uint64_t>(
                config.delivery_segment_rotation_retry_ms) * ns_per_ms});
    auto result = supervisor.start(monotonic_now_ns());
    if (result.connected) {
        log_event("INFO", "interpretation_client_connected",
                  supervisor.lifecycle_status().generation);
    } else {
        log_event("WARN", "interpretation_client_connect_deferred");
    }
    if (result.terminal) {
        log_event("ERROR", "interpretation_client_reconnect_exhausted");
        supervisor.stop();
        return finish(
            config, evidence, 2, "reconnect_exhausted", &supervisor,
            &rotation_policy);
    }

    const auto status_interval_ns =
        static_cast<std::uint64_t>(config.status_interval_ms) * ns_per_ms;
    auto next_status_ns = monotonic_now_ns();
    while (!stop_requested()) {
        const auto now_ns = monotonic_now_ns();
        result = supervisor.tick(now_ns, config.poll_timeout_ms);
        if (result.connected)
            log_event("INFO", "interpretation_client_connected",
                      supervisor.lifecycle_status().generation);
        if (result.disconnected)
            log_event("WARN", "interpretation_client_generation_failed",
                      supervisor.lifecycle_status().generation);
        if (delivery_sink && delivery_sink->failed()) {
            log_event("ERROR", "interpretation_client_delivery_failed",
                      supervisor.lifecycle_status().generation);
            supervisor.stop();
            return finish(
                config, evidence, 4, "delivery_runtime_failed", &supervisor,
                &rotation_policy);
        }
        const auto rotation_decision = rotation_policy.evaluate({
            now_ns,
            delivery_sink == nullptr ? 0 :
                delivery_sink->current_segment_records(),
            delivery_sink == nullptr ? 0 :
                delivery_sink->current_segment_committed_bytes(),
            delivery_sink != nullptr && delivery_sink->ready(),
            delivery_sink != nullptr &&
                delivery_sink->transaction_active(),
        });
        if (rotation_decision ==
            core::interpretation::DeliveryRotationDecision::Rotate) {
            core::interpretation::AsyncDeliveryRotationStatus
                rotation_status = core::interpretation::
                    AsyncDeliveryRotationStatus::StorageRotationFailed;
            std::uint64_t published_generation = 0;
            bool rotated = false;
            if (chained) {
                evidence.last_rotation_route =
                    delivery_sink->segment_catalog_capacity_remaining() == 0
                        ? "epoch_transition" : "within_epoch";
                const auto rotation = delivery_sink->rotate_chained_segment(
                    config.delivery_segment_base_path,
                    config.delivery_catalog_base_path,
                    config.delivery_catalog_chain_path,
                    config.delivery_catalog_chain_retention,
                    chain_limits(config),
                    config.delivery_segment_rotation_admission_timeout_ms,
                    hooks.rotation_observer);
                rotation_status = rotation.status;
                rotated = static_cast<bool>(rotation);
                if (rotation.kind) {
                    evidence.last_rotation_route =
                        *rotation.kind == core::interpretation::
                                AsyncDeliveryChainRotationKind::WithinEpoch
                            ? "within_epoch" : "epoch_transition";
                }
                if (rotation.published_chain) {
                    published_generation =
                        rotation.published_chain->chain.generation;
                    evidence.authority_generation = published_generation;
                    evidence.authority_epoch = rotation.published_chain->chain.
                        active_epoch_index;
                    evidence.authority_catalog_segments =
                        rotation.published_chain->chain.active_segment_count;
                }
            } else {
                const auto rotation = delivery_sink->rotate_segment(
                    config.delivery_segment_base_path,
                    config.delivery_segment_catalog_path,
                    config.delivery_segment_catalog_retention,
                    segment_limits(config),
                    config.delivery_segment_rotation_admission_timeout_ms,
                    hooks.rotation_observer);
                rotation_status = rotation.status;
                rotated = static_cast<bool>(rotation);
                evidence.last_rotation_route = "standalone";
                if (rotation.storage.published_catalog) {
                    published_generation = rotation.storage
                        .published_catalog->catalog.generation;
                    evidence.authority_generation = published_generation;
                    evidence.authority_catalog_segments = rotation.storage
                        .published_catalog->catalog.segments.size();
                }
            }
            evidence.last_rotation_status =
                rotation_status_name(rotation_status);
            if (rotated) {
                rotation_policy.record_success();
                if (!chained) {
                    ++evidence.standalone_rotations;
                } else if (std::string(evidence.last_rotation_route) ==
                           "within_epoch") {
                    ++evidence.within_epoch_rotations;
                } else {
                    ++evidence.epoch_transition_rotations;
                }
                log_event("INFO",
                          chained
                              ? "interpretation_client_delivery_chain_rotated"
                              : "interpretation_client_delivery_segment_rotated",
                          published_generation);
            } else {
                rotation_policy.record_failure(now_ns);
                log_event("ERROR",
                          "interpretation_client_delivery_rotation_failed",
                          supervisor.lifecycle_status().generation,
                          static_cast<int>(rotation_status));
                if (!retryable_rotation_failure(rotation_status)) {
                    supervisor.stop();
                    return finish(
                        config, evidence, 4, "delivery_rotation_failed",
                        &supervisor, &rotation_policy);
                }
            }
        }
        if (now_ns >= next_status_ns) {
            if (!write_metrics(
                    config.prometheus_output_path, &supervisor,
                    &rotation_policy, evidence)) {
                log_event("ERROR", "interpretation_client_metrics_write_failed");
                supervisor.stop();
                return 3;
            }
            next_status_ns = now_ns >
                    std::numeric_limits<std::uint64_t>::max() - status_interval_ns
                ? std::numeric_limits<std::uint64_t>::max()
                : now_ns + status_interval_ns;
        }
        if (result.terminal) {
            log_event("ERROR", "interpretation_client_reconnect_exhausted",
                      supervisor.lifecycle_status().generation);
            supervisor.stop();
            return finish(
                config, evidence, 2, "reconnect_exhausted", &supervisor,
                &rotation_policy);
        }
        if (config.idle_sleep_ms != 0)
            std::this_thread::sleep_for(
                std::chrono::milliseconds(config.idle_sleep_ms));
    }

    log_event("INFO", "interpretation_client_stopping",
              supervisor.lifecycle_status().generation);
    supervisor.stop();
    return finish(
        config, evidence, 0, "clean_stop", &supervisor, &rotation_policy);
}

}  // namespace app
