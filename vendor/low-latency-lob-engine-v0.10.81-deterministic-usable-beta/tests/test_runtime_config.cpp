#include "app/RuntimeConfig.h"

#include <cassert>
#include <filesystem>
#include <fstream>

int main() {
    const auto path =
        std::filesystem::temp_directory_path() / "lob-runtime-config-test.conf";
    {
        std::ofstream output(path);
        output
            << "[engine]\nmode = replay\nadapter = legacy_synthetic\npcap_path = "
               "capture.pcap\nresume_state = false\n"
               "active_order_capacity = 777\nparticipant_position_capacity = 333\n"
               "match_capacity = 444\n"
               "[moldudp]\nsession = TEST\nmulticast_group = "
               "239.1.1.1\nmulticast_port = 17001\n"
               "source_address = 10.0.0.1\nsource_port = 30000\n"
               "feed_id = 7\nchannel_id = 9\ntrading_day = 20260831\n"
               "validate_checksums "
               "= false\n"
               "[souptcp]\nbuffer_enabled = false\nbuffer_max_messages = 321\n"
               "buffer_max_bytes = 654321\nretry_limit = 7\n"
               "retry_initial_backoff_ms = 11\nretry_max_backoff_ms = 99\n"
               "retry_max_elapsed_ms = 999\n"
               "[persistence]\njournal_path = /tmp/events\nsnapshot_path = "
               "/tmp/snapshot\n"
               "backend = legacy_lobevt1\nsync_mode = full\n"
               "journal_rotate_bytes = 8192\njournal_retention_segments = 7\n"
               "archive_batch_size = 32\n"
               "snapshot_interval_events = 1234\nsnapshot_retention_count = 3\n"
               "[runtime]\nengine_core_id = 9\nengine_realtime = true\n"
               "stop_on_gap = false\nwatchdog_enabled = false\nwatchdog_timeout_ms "
               "= 1000\n"
               "[monitoring]\nmetrics_port = 19108\n"
               "[interpretation_export]\nenabled = true\ntransport = spsc\n"
               "capacity = 1024\nschema_version = 2\n"
               "mode = in_process_spsc\noverflow_policy = mark_invalid\n"
               "publish_normalized_events = true\npublish_snapshots = true\n";
    }
    app::RuntimeConfig config;
    std::string error;
    assert(app::load_runtime_config(path.string(), config, error));
    assert(config.mode == app::RuntimeConfig::Mode::REPLAY);
    assert(config.adapter == app::RuntimeConfig::Adapter::LEGACY_SYNTHETIC);
    assert(config.active_order_capacity == 777);
    assert(config.participant_position_capacity == 333);
    assert(config.match_capacity == 444);
    assert(config.pcap_path == "capture.pcap");
    assert(!config.resume_state && !config.stop_on_gap);
    assert(config.multicast_port == 17001 && config.metrics_port == 19108);
    assert(config.source_address == "10.0.0.1" && config.source_port == 30000);
    assert(config.feed_id == 7 && config.channel_id == 9 &&
           config.trading_day == 20260831);
    assert(!config.validate_checksums);
    assert(!config.recovery_buffer_enabled);
    assert(config.recovery_buffer_max_messages == 321);
    assert(config.recovery_buffer_max_bytes == 654321);
    assert(config.recovery_retry_limit == 7);
    assert(config.recovery_initial_backoff_ms == 11);
    assert(config.recovery_max_backoff_ms == 99);
    assert(config.recovery_max_elapsed_ms == 999);
    assert(config.journal_rotate_bytes == 8192 &&
           config.journal_retention_segments == 7);
    assert(config.persistence_backend ==
           app::RuntimeConfig::PersistenceBackend::LEGACY_LOBEVT1);
    assert(config.persistence_sync == app::RuntimeConfig::PersistenceSync::FULL);
    assert(config.archive_batch_size == 32);
    assert(config.engine_core_id == 9 && config.engine_realtime);
    assert(config.snapshot_interval_events == 1234 &&
           config.snapshot_retention_count == 3);
    assert(!config.watchdog_enabled && config.watchdog_timeout_ms == 1000);
    assert(config.interpretation_export_enabled &&
           config.interpretation_export_capacity == 1024 &&
           config.interpretation_export_mode == "in_process_spsc" &&
           config.interpretation_export_overflow_policy == "mark_invalid" &&
           config.interpretation_publish_normalized_events &&
           config.interpretation_publish_snapshots);
    {
        std::ofstream output(path);
        output << "[engine]\nmode = replay\npcap_path = capture.pcap\n"
                  "[persistence]\nbackend = portable_v3_v2\n"
                  "[interpretation_export]\nenabled = true\n"
                  "transport = unix_stream\nmode = unix_stream\n"
                  "socket_path = /tmp/interpretation.sock\n"
                  "max_pending_bytes = 4096\ncontrol_enabled = true\n"
                  "control_socket_path = /tmp/interpretation-control.sock\n"
                  "control_max_pending_bytes = 8192\nreplay_max_events = 128\n"
                  "replay_max_bytes = 65536\nreplay_enabled = true\n"
                  "replay_socket_path = /tmp/interpretation-replay.sock\n"
                  "replay_max_pending_bytes = 131072\npublish_snapshots = true\n";
    }
    app::RuntimeConfig unix_transport;
    assert(app::load_runtime_config(path.string(), unix_transport, error));
    assert(unix_transport.interpretation_export_transport == "unix_stream" &&
           unix_transport.interpretation_export_mode == "unix_stream" &&
           unix_transport.interpretation_export_socket_path ==
               "/tmp/interpretation.sock" &&
           unix_transport.interpretation_export_max_pending_bytes == 4096 &&
           unix_transport.interpretation_control_enabled &&
           unix_transport.interpretation_control_socket_path ==
               "/tmp/interpretation-control.sock" &&
           unix_transport.interpretation_control_max_pending_bytes == 8192 &&
           unix_transport.interpretation_replay_max_events == 128 &&
           unix_transport.interpretation_replay_max_bytes == 65536 &&
           unix_transport.interpretation_replay_enabled &&
           unix_transport.interpretation_replay_socket_path ==
               "/tmp/interpretation-replay.sock" &&
           unix_transport.interpretation_replay_max_pending_bytes == 131072);
    {
        std::ofstream output(path);
        output << "[engine]\nmode = replay\npcap_path = capture.pcap\n"
                  "[persistence]\njournal_rotate_bytes = invalid\n";
    }
    assert(!app::load_runtime_config(path.string(), config, error));
    {
        std::ofstream output(path);
        output << "[engine]\nmode = replay\npcap_path = capture.pcap\n"
                  "[persistence]\nbackend = portable_v3_v2\nsync_mode = none\n";
    }
    app::RuntimeConfig portable;
    assert(app::load_runtime_config(path.string(), portable, error));
    assert(portable.persistence_backend ==
           app::RuntimeConfig::PersistenceBackend::PORTABLE_V3_V2);
    assert(portable.persistence_sync ==
           app::RuntimeConfig::PersistenceSync::NONE);
    {
        std::ofstream output(path);
        output << "[engine]\nmode = replay\npcap_path = capture.pcap\n"
                  "[persistence]\nbackend = portable_v3_v2\n"
                  "journal_rotate_bytes = 4096\n";
    }
    app::RuntimeConfig portable_rotation;
    assert(!app::load_runtime_config(path.string(), portable_rotation, error));
    {
        std::ofstream output(path);
        output << "[engine]\nmode = replay\npcap_path = capture.pcap\n"
                  "[persistence]\nbackend = invalid\n";
    }
    app::RuntimeConfig invalid_backend;
    assert(!app::load_runtime_config(path.string(), invalid_backend, error));
    {
        std::ofstream output(path);
        output << "[engine]\nmode = replay\npcap_path = capture.pcap\n"
                  "order_id_capacity = 888\n";
    }
    assert(app::load_runtime_config(path.string(), config, error));
    assert(config.active_order_capacity == 888);

    {
        std::ofstream output(path);
        output << "[engine]\nmode = live\n"
                  "[moldudp]\nmulticast_group = 239.1.1.1\n"
                  "[souptcp]\nhost = 127.0.0.1\nport = 18000\n"
                  "username = user\npassword = pass\nbuffer_enabled = true\n"
                  "retry_limit = 3\nretry_initial_backoff_ms = 10\n"
                  "retry_max_backoff_ms = 40\nretry_max_elapsed_ms = 100\n"
                  "[runtime]\nstop_on_gap = true\n";
    }
    app::RuntimeConfig live;
    assert(app::load_runtime_config(path.string(), live, error));
    assert(live.recovery_buffer_enabled && live.recovery_retry_limit == 3);

    {
        std::ofstream output(path);
        output << "[engine]\nmode = live\n"
                  "[moldudp]\nmulticast_group = 239.1.1.1\n"
                  "[souptcp]\nhost = 127.0.0.1\nport = 18000\n"
                  "username = user\npassword = pass\nbuffer_enabled = true\n"
                  "retry_initial_backoff_ms = 100\n"
                  "retry_max_backoff_ms = 10\n"
                  "[runtime]\nstop_on_gap = true\n";
    }
    app::RuntimeConfig invalid_bounds;
    assert(!app::load_runtime_config(path.string(), invalid_bounds, error));

    {
        std::ofstream output(path);
        output << "[engine]\nmode = live\n"
                  "[moldudp]\nmulticast_group = 239.1.1.1\n"
                  "[souptcp]\nhost = 127.0.0.1\nport = 18000\n"
                  "username = user\npassword = pass\nbuffer_enabled = true\n"
                  "[runtime]\nstop_on_gap = false\n";
    }
    app::RuntimeConfig invalid_policy;
    assert(!app::load_runtime_config(path.string(), invalid_policy, error));
    std::filesystem::remove(path);
    return 0;
}
