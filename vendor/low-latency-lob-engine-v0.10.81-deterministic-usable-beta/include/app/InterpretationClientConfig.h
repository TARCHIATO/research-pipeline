#ifndef APP_INTERPRETATION_CLIENT_CONFIG_H
#define APP_INTERPRETATION_CLIENT_CONFIG_H

#include <cstddef>
#include <cstdint>
#include <string>

namespace app {

enum class InterpretationClientFileSyncMode : std::uint8_t {
    None,
    Data,
    Full,
};

struct InterpretationClientConfig final {
    std::string data_socket_path =
        "/var/run/lob-engine/interpretation.sock";
    std::string control_socket_path =
        "/var/run/lob-engine/interpretation-control.sock";
    std::string replay_socket_path =
        "/var/run/lob-engine/interpretation-replay.sock";
    bool require_snapshot_before_events = true;
    std::size_t maximum_stream_buffer_bytes = 2u * 1024u * 1024u;
    std::size_t maximum_replay_response_bytes = 8u * 1024u * 1024u;
    std::size_t maximum_replay_frames = 1'000'000;
    std::size_t maximum_replay_bytes = 64u * 1024u * 1024u;
    std::uint32_t request_timeout_ms = 1000;
    std::uint32_t poll_timeout_ms = 50;

    std::uint32_t reconnect_maximum_attempts = 5;
    std::uint32_t reconnect_initial_backoff_ms = 25;
    std::uint32_t reconnect_maximum_backoff_ms = 1000;
    std::uint32_t reconnect_maximum_elapsed_ms = 10'000;

    std::uint32_t heartbeat_interval_ms = 1000;
    std::uint32_t heartbeat_timeout_ms = 1000;

    std::uint32_t idle_sleep_ms = 1;
    std::uint32_t status_interval_ms = 1000;
    std::string prometheus_output_path;
    std::string delivery_file_path;
    std::string delivery_segment_base_path;
    std::string delivery_segment_catalog_path;
    std::size_t delivery_segment_catalog_retention = 2;
    std::string delivery_catalog_base_path;
    std::string delivery_catalog_chain_path;
    std::string delivery_catalog_chain_legacy_catalog_path;
    std::size_t delivery_catalog_chain_retention = 2;
    std::size_t delivery_segment_catalog_maximum_segments = 4096;
    std::uint64_t delivery_segment_rotation_bytes = 0;
    std::uint32_t delivery_segment_rotation_retry_ms = 1000;
    std::uint32_t delivery_segment_rotation_admission_timeout_ms = 5000;
    std::size_t delivery_queue_capacity = 65'536;
    std::size_t delivery_maximum_transaction_records = 1'000'002;
    std::uint32_t delivery_producer_wait_ms = 1000;
    std::uint64_t delivery_maximum_file_bytes = UINT64_C(64) << 30;
    std::uint32_t delivery_maximum_record_bytes = (1u << 20) + 80u;
    InterpretationClientFileSyncMode delivery_sync_mode =
        InterpretationClientFileSyncMode::Data;
    bool delivery_repair_incomplete_tail = true;
    std::uint32_t delivery_worker_idle_wait_ms = 1;
};

[[nodiscard]] bool load_interpretation_client_config(
    const std::string& path,
    InterpretationClientConfig& config,
    std::string& error);

}  // namespace app

#endif
