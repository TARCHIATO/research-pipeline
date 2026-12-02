#ifndef APP_RUNTIME_CONFIG_H
#define APP_RUNTIME_CONFIG_H

#include <cstddef>
#include <cstdint>
#include <string>

namespace app {

struct RuntimeConfig {
    enum class Mode { LIVE,
                      REPLAY };
    enum class Adapter { NASDAQ_ITCH50,
                         LEGACY_SYNTHETIC };
    enum class PersistenceBackend { LEGACY_LOBEVT1,
                                    PORTABLE_V3_V2 };
    enum class PersistenceSync { NONE,
                                 DATA,
                                 FULL };

    Mode mode = Mode::LIVE;
    Adapter adapter = Adapter::NASDAQ_ITCH50;
    std::string pcap_path;
    bool resume_state = true;

    std::string multicast_group = "239.10.10.10";
    uint16_t multicast_port = 17000;
    std::string network_interface;
    std::string session = "NASDAQMAIN";
    std::string source_address;
    uint16_t source_port = 0;
    uint16_t feed_id = 1;
    uint16_t channel_id = 1;
    uint32_t trading_day = 0;
    bool validate_checksums = true;
    std::size_t receive_buffer_bytes = 16u * 1024u * 1024u;

    std::string recovery_host;
    uint16_t recovery_port = 0;
    std::string recovery_username;
    std::string recovery_password;
    uint32_t recovery_connect_timeout_ms = 2000;
    uint32_t recovery_read_timeout_ms = 2000;
    bool recovery_buffer_enabled = false;
    std::size_t recovery_buffer_max_messages = 4'096;
    std::size_t recovery_buffer_max_bytes = 1u * 1024u * 1024u;
    uint32_t recovery_retry_limit = 5;
    uint32_t recovery_initial_backoff_ms = 25;
    uint32_t recovery_max_backoff_ms = 1000;
    uint32_t recovery_max_elapsed_ms = 10'000;

    std::string journal_path = "lob_events.bin";
    std::string snapshot_path = "book.snapshot";
    PersistenceBackend persistence_backend = PersistenceBackend::LEGACY_LOBEVT1;
    PersistenceSync persistence_sync = PersistenceSync::DATA;
    std::size_t mmap_initial_capacity_bytes = std::size_t{1} << 30;
    std::size_t journal_rotate_bytes = 0;
    std::size_t journal_retention_segments = 4;
    std::size_t archive_batch_size = 256;
    std::size_t snapshot_interval_events = 0;
    std::size_t snapshot_retention_count = 2;
    std::size_t order_capacity = 1'000'000;
    std::size_t active_order_capacity = 1u << 20;
    std::size_t participant_position_capacity = 65'536;
    std::size_t match_capacity = 1u << 20;

    int engine_core_id = 2;
    bool engine_realtime = false;
    int archiver_core_id = 3;
    int multicast_core_id = 4;
    uint32_t idle_sleep_ns = 0;

    std::string metrics_bind = "127.0.0.1";
    uint16_t metrics_port = 9108;

    bool stop_on_gap = true;
    bool write_snapshot_on_shutdown = true;
    bool watchdog_enabled = true;
    uint32_t watchdog_timeout_ms = 5000;

    bool interpretation_export_enabled = false;
    std::string interpretation_export_transport = "spsc";
    std::string interpretation_export_mode = "in_process_spsc";
    std::string interpretation_export_overflow_policy = "mark_invalid";
    std::string interpretation_export_socket_path =
        "/var/run/lob-engine/interpretation.sock";
    std::size_t interpretation_export_max_pending_bytes = 8u * 1024u * 1024u;
    bool interpretation_control_enabled = false;
    std::string interpretation_control_socket_path =
        "/var/run/lob-engine/interpretation-control.sock";
    std::size_t interpretation_control_max_pending_bytes = 64u * 1024u;
    std::size_t interpretation_replay_max_events = 0;
    std::size_t interpretation_replay_max_bytes = 0;
    bool interpretation_replay_enabled = false;
    std::string interpretation_replay_socket_path =
        "/var/run/lob-engine/interpretation-replay.sock";
    std::size_t interpretation_replay_max_pending_bytes = 8u * 1024u * 1024u;
    std::size_t interpretation_export_capacity = 65'536;
    uint32_t interpretation_export_schema_version = 2;
    bool interpretation_publish_events = false;
    // Backward-compatible spelling accepted for v0.10.1 configurations.
    bool interpretation_publish_normalized_events = false;
    bool interpretation_publish_quality_records = false;
    bool interpretation_publish_control_records = false;
    bool interpretation_publish_snapshots = false;
    bool interpretation_fail_closed_on_overflow = true;
};

bool load_runtime_config(const std::string &path, RuntimeConfig &config,
                         std::string &error);

} // namespace app

#endif
