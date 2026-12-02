#include "app/RuntimeConfig.h"

#include <cctype>
#include <charconv>
#include <fstream>
#include <limits>
#include <string_view>

namespace app {
namespace {

std::string trim(std::string value) {
    auto not_space = [](unsigned char c) { return !std::isspace(c); };
    while (!value.empty() &&
           !not_space(static_cast<unsigned char>(value.front())))
        value.erase(value.begin());
    while (!value.empty() && !not_space(static_cast<unsigned char>(value.back())))
        value.pop_back();
    return value;
}

bool parse_u64(const std::string &text, uint64_t &value) {
    const char *first = text.data();
    const char *last = first + text.size();
    auto result = std::from_chars(first, last, value);
    return result.ec == std::errc{} && result.ptr == last;
}

bool parse_bool(const std::string &text, bool &value) {
    if (text == "true" || text == "1" || text == "yes" || text == "on") {
        value = true;
        return true;
    }
    if (text == "false" || text == "0" || text == "no" || text == "off") {
        value = false;
        return true;
    }
    return false;
}

bool assign(const std::string &section, const std::string &key,
            const std::string &value, RuntimeConfig &c, std::string &error) {
    if (section == "engine" && key == "mode") {
        if (value == "live")
            c.mode = RuntimeConfig::Mode::LIVE;
        else if (value == "replay")
            c.mode = RuntimeConfig::Mode::REPLAY;
        else {
            error = "engine.mode must be live or replay";
            return false;
        }
        return true;
    }
    if (section == "engine" && key == "adapter") {
        if (value == "nasdaq_itch50") {
            c.adapter = RuntimeConfig::Adapter::NASDAQ_ITCH50;
        } else if (value == "legacy_synthetic") {
            c.adapter = RuntimeConfig::Adapter::LEGACY_SYNTHETIC;
        } else {
            error = "engine.adapter must be nasdaq_itch50 or legacy_synthetic";
            return false;
        }
        return true;
    }
    if (section == "engine" && key == "pcap_path") {
        c.pcap_path = value;
        return true;
    }
    if (section == "engine" && key == "resume_state") {
        if (!parse_bool(value, c.resume_state)) {
            error = "invalid engine.resume_state";
            return false;
        }
        return true;
    }
    if (section == "engine" && key == "order_capacity") {
        uint64_t v{};
        if (!parse_u64(value, v) || v == 0) {
            error = "invalid engine.order_capacity";
            return false;
        }
        c.order_capacity = static_cast<std::size_t>(v);
        return true;
    }
    if (section == "engine" &&
        (key == "active_order_capacity" || key == "order_id_capacity")) {
        uint64_t v{};
        if (!parse_u64(value, v) || v == 0 ||
            v > static_cast<uint64_t>(std::numeric_limits<std::size_t>::max())) {
            error = "invalid engine.active_order_capacity";
            return false;
        }
        c.active_order_capacity = static_cast<std::size_t>(v);
        return true;
    }
    if (section == "engine" && key == "participant_position_capacity") {
        uint64_t v{};
        if (!parse_u64(value, v) || v == 0 ||
            v > static_cast<uint64_t>(std::numeric_limits<std::size_t>::max())) {
            error = "invalid engine.participant_position_capacity";
            return false;
        }
        c.participant_position_capacity = static_cast<std::size_t>(v);
        return true;
    }
    if (section == "engine" && key == "match_capacity") {
        uint64_t v{};
        if (!parse_u64(value, v) || v == 0 ||
            v > static_cast<uint64_t>(std::numeric_limits<std::size_t>::max())) {
            error = "invalid engine.match_capacity";
            return false;
        }
        c.match_capacity = static_cast<std::size_t>(v);
        return true;
    }
    if (section == "moldudp" && key == "session") {
        c.session = value;
        return true;
    }
    if (section == "moldudp" && key == "multicast_group") {
        c.multicast_group = value;
        return true;
    }
    if (section == "moldudp" && key == "interface") {
        c.network_interface = value;
        return true;
    }
    if (section == "moldudp" && key == "source_address") {
        c.source_address = value;
        return true;
    }
    if (section == "moldudp" && key == "validate_checksums") {
        if (!parse_bool(value, c.validate_checksums)) {
            error = "invalid moldudp.validate_checksums";
            return false;
        }
        return true;
    }
    if (section == "moldudp" && key == "source_port") {
        uint64_t v{};
        if (!parse_u64(value, v) || v > 65535) {
            error = "invalid moldudp.source_port";
            return false;
        }
        c.source_port = static_cast<uint16_t>(v);
        return true;
    }
    if (section == "moldudp" && key == "feed_id") {
        uint64_t v{};
        if (!parse_u64(value, v) || v > UINT16_MAX) {
            error = "invalid moldudp.feed_id";
            return false;
        }
        c.feed_id = static_cast<uint16_t>(v);
        return true;
    }
    if (section == "moldudp" && key == "channel_id") {
        uint64_t v{};
        if (!parse_u64(value, v) || v > UINT16_MAX) {
            error = "invalid moldudp.channel_id";
            return false;
        }
        c.channel_id = static_cast<uint16_t>(v);
        return true;
    }
    if (section == "moldudp" && key == "trading_day") {
        uint64_t v{};
        if (!parse_u64(value, v) || v > UINT32_MAX) {
            error = "invalid moldudp.trading_day";
            return false;
        }
        c.trading_day = static_cast<uint32_t>(v);
        return true;
    }
    if (section == "moldudp" && key == "multicast_port") {
        uint64_t v{};
        if (!parse_u64(value, v) || v == 0 || v > 65535) {
            error = "invalid moldudp.multicast_port";
            return false;
        }
        c.multicast_port = static_cast<uint16_t>(v);
        return true;
    }
    if (section == "moldudp" && key == "receive_buffer_bytes") {
        uint64_t v{};
        if (!parse_u64(value, v) || v < 65536) {
            error = "invalid moldudp.receive_buffer_bytes";
            return false;
        }
        c.receive_buffer_bytes = static_cast<std::size_t>(v);
        return true;
    }
    if (section == "souptcp" && key == "host") {
        c.recovery_host = value;
        return true;
    }
    if (section == "souptcp" && key == "username") {
        c.recovery_username = value;
        return true;
    }
    if (section == "souptcp" && key == "password") {
        c.recovery_password = value;
        return true;
    }
    if (section == "souptcp" && (key == "port" || key == "recovery_port")) {
        uint64_t v{};
        if (!parse_u64(value, v) || v > 65535) {
            error = "invalid souptcp.port";
            return false;
        }
        c.recovery_port = static_cast<uint16_t>(v);
        return true;
    }
    if (section == "souptcp" && key == "connect_timeout_ms") {
        uint64_t v{};
        if (!parse_u64(value, v) || v == 0) {
            error = "invalid souptcp.connect_timeout_ms";
            return false;
        }
        c.recovery_connect_timeout_ms = static_cast<uint32_t>(v);
        return true;
    }
    if (section == "souptcp" && key == "read_timeout_ms") {
        uint64_t v{};
        if (!parse_u64(value, v) || v == 0) {
            error = "invalid souptcp.read_timeout_ms";
            return false;
        }
        c.recovery_read_timeout_ms = static_cast<uint32_t>(v);
        return true;
    }
    if (section == "souptcp" && key == "buffer_enabled") {
        if (!parse_bool(value, c.recovery_buffer_enabled)) {
            error = "invalid souptcp.buffer_enabled";
            return false;
        }
        return true;
    }
    if (section == "souptcp" && key == "buffer_max_messages") {
        uint64_t v{};
        if (!parse_u64(value, v) || v == 0 ||
            v > static_cast<uint64_t>(std::numeric_limits<std::size_t>::max())) {
            error = "invalid souptcp.buffer_max_messages";
            return false;
        }
        c.recovery_buffer_max_messages = static_cast<std::size_t>(v);
        return true;
    }
    if (section == "souptcp" && key == "buffer_max_bytes") {
        uint64_t v{};
        if (!parse_u64(value, v) || v == 0 ||
            v > static_cast<uint64_t>(std::numeric_limits<std::size_t>::max())) {
            error = "invalid souptcp.buffer_max_bytes";
            return false;
        }
        c.recovery_buffer_max_bytes = static_cast<std::size_t>(v);
        return true;
    }
    if (section == "souptcp" && key == "retry_limit") {
        uint64_t v{};
        if (!parse_u64(value, v) || v == 0 || v > UINT32_MAX) {
            error = "invalid souptcp.retry_limit";
            return false;
        }
        c.recovery_retry_limit = static_cast<uint32_t>(v);
        return true;
    }
    if (section == "souptcp" && key == "retry_initial_backoff_ms") {
        uint64_t v{};
        if (!parse_u64(value, v) || v == 0 || v > UINT32_MAX) {
            error = "invalid souptcp.retry_initial_backoff_ms";
            return false;
        }
        c.recovery_initial_backoff_ms = static_cast<uint32_t>(v);
        return true;
    }
    if (section == "souptcp" && key == "retry_max_backoff_ms") {
        uint64_t v{};
        if (!parse_u64(value, v) || v == 0 || v > UINT32_MAX) {
            error = "invalid souptcp.retry_max_backoff_ms";
            return false;
        }
        c.recovery_max_backoff_ms = static_cast<uint32_t>(v);
        return true;
    }
    if (section == "souptcp" && key == "retry_max_elapsed_ms") {
        uint64_t v{};
        if (!parse_u64(value, v) || v == 0 || v > UINT32_MAX) {
            error = "invalid souptcp.retry_max_elapsed_ms";
            return false;
        }
        c.recovery_max_elapsed_ms = static_cast<uint32_t>(v);
        return true;
    }
    if (section == "persistence" && key == "journal_path") {
        c.journal_path = value;
        return true;
    }
    if (section == "persistence" && key == "snapshot_path") {
        c.snapshot_path = value;
        return true;
    }
    if (section == "persistence" && key == "backend") {
        if (value == "legacy_lobevt1") {
            c.persistence_backend = RuntimeConfig::PersistenceBackend::LEGACY_LOBEVT1;
        } else if (value == "portable_v3_v2") {
            c.persistence_backend = RuntimeConfig::PersistenceBackend::PORTABLE_V3_V2;
        } else {
            error = "persistence.backend must be legacy_lobevt1 or portable_v3_v2";
            return false;
        }
        return true;
    }
    if (section == "persistence" && key == "sync_mode") {
        if (value == "none") {
            c.persistence_sync = RuntimeConfig::PersistenceSync::NONE;
        } else if (value == "data") {
            c.persistence_sync = RuntimeConfig::PersistenceSync::DATA;
        } else if (value == "full") {
            c.persistence_sync = RuntimeConfig::PersistenceSync::FULL;
        } else {
            error = "persistence.sync_mode must be none, data, or full";
            return false;
        }
        return true;
    }
    if (section == "persistence" && key == "mmap_initial_capacity_bytes") {
        uint64_t v{};
        if (!parse_u64(value, v) || v < 4096) {
            error = "invalid persistence.mmap_initial_capacity_bytes";
            return false;
        }
        c.mmap_initial_capacity_bytes = static_cast<std::size_t>(v);
        return true;
    }
    if (section == "persistence" && key == "journal_rotate_bytes") {
        uint64_t v{};
        if (!parse_u64(value, v)) {
            error = "invalid persistence.journal_rotate_bytes";
            return false;
        }
        c.journal_rotate_bytes = static_cast<std::size_t>(v);
        return true;
    }
    if (section == "persistence" && key == "journal_retention_segments") {
        uint64_t v{};
        if (!parse_u64(value, v) || v == 0) {
            error = "invalid persistence.journal_retention_segments";
            return false;
        }
        c.journal_retention_segments = static_cast<std::size_t>(v);
        return true;
    }
    if (section == "persistence" && key == "archive_batch_size") {
        uint64_t v{};
        if (!parse_u64(value, v) || v == 0 || v > 256) {
            error = "invalid persistence.archive_batch_size";
            return false;
        }
        c.archive_batch_size = static_cast<std::size_t>(v);
        return true;
    }
    if (section == "persistence" && key == "snapshot_interval_events") {
        uint64_t v{};
        if (!parse_u64(value, v)) {
            error = "invalid persistence.snapshot_interval_events";
            return false;
        }
        c.snapshot_interval_events = static_cast<std::size_t>(v);
        return true;
    }
    if (section == "persistence" && key == "snapshot_retention_count") {
        uint64_t v{};
        if (!parse_u64(value, v) || v == 0) {
            error = "invalid persistence.snapshot_retention_count";
            return false;
        }
        c.snapshot_retention_count = static_cast<std::size_t>(v);
        return true;
    }
    if (section == "runtime" && key == "engine_core_id") {
        uint64_t v{};
        if (!parse_u64(value, v) || v > INT32_MAX) {
            error = "invalid runtime.engine_core_id";
            return false;
        }
        c.engine_core_id = static_cast<int>(v);
        return true;
    }
    if (section == "runtime" && key == "engine_realtime") {
        if (!parse_bool(value, c.engine_realtime)) {
            error = "invalid runtime.engine_realtime";
            return false;
        }
        return true;
    }
    if (section == "runtime" && key == "archiver_core_id") {
        uint64_t v{};
        if (!parse_u64(value, v) || v > INT32_MAX) {
            error = "invalid runtime.archiver_core_id";
            return false;
        }
        c.archiver_core_id = static_cast<int>(v);
        return true;
    }
    if (section == "runtime" && key == "multicast_core_id") {
        uint64_t v{};
        if (!parse_u64(value, v)) {
            error = "invalid runtime.multicast_core_id";
            return false;
        }
        c.multicast_core_id = static_cast<int>(v);
        return true;
    }
    if (section == "runtime" && key == "idle_sleep_ns") {
        uint64_t v{};
        if (!parse_u64(value, v)) {
            error = "invalid runtime.idle_sleep_ns";
            return false;
        }
        c.idle_sleep_ns = static_cast<uint32_t>(v);
        return true;
    }
    if (section == "runtime" && key == "stop_on_gap") {
        if (!parse_bool(value, c.stop_on_gap)) {
            error = "invalid runtime.stop_on_gap";
            return false;
        }
        return true;
    }
    if (section == "runtime" && key == "write_snapshot_on_shutdown") {
        if (!parse_bool(value, c.write_snapshot_on_shutdown)) {
            error = "invalid runtime.write_snapshot_on_shutdown";
            return false;
        }
        return true;
    }
    if (section == "runtime" && key == "watchdog_enabled") {
        if (!parse_bool(value, c.watchdog_enabled)) {
            error = "invalid runtime.watchdog_enabled";
            return false;
        }
        return true;
    }
    if (section == "runtime" && key == "watchdog_timeout_ms") {
        uint64_t v{};
        if (!parse_u64(value, v) || v < 250 || v > UINT32_MAX) {
            error = "invalid runtime.watchdog_timeout_ms";
            return false;
        }
        c.watchdog_timeout_ms = static_cast<uint32_t>(v);
        return true;
    }
    if (section == "monitoring" && key == "metrics_bind") {
        c.metrics_bind = value;
        return true;
    }
    if (section == "monitoring" && key == "metrics_port") {
        uint64_t v{};
        if (!parse_u64(value, v) || v > 65535) {
            error = "invalid monitoring.metrics_port";
            return false;
        }
        c.metrics_port = static_cast<uint16_t>(v);
        return true;
    }
    if (section == "interpretation_export" && key == "enabled") {
        if (!parse_bool(value, c.interpretation_export_enabled)) {
            error = "invalid interpretation_export.enabled";
            return false;
        }
        return true;
    }
    if (section == "interpretation_export" && key == "transport") {
        if (value != "spsc" && value != "unix_stream") {
            error = "interpretation_export.transport must be spsc or unix_stream";
            return false;
        }
        c.interpretation_export_transport = value;
        return true;
    }
    if (section == "interpretation_export" && key == "mode") {
        if (value != "in_process_spsc" && value != "unix_stream") {
            error = "interpretation_export.mode must be in_process_spsc or unix_stream";
            return false;
        }
        c.interpretation_export_mode = value;
        return true;
    }
    if (section == "interpretation_export" && key == "overflow_policy") {
        if (value != "mark_invalid") {
            error = "interpretation_export.overflow_policy must be mark_invalid";
            return false;
        }
        c.interpretation_export_overflow_policy = value;
        return true;
    }
    if (section == "interpretation_export" && key == "socket_path") {
        c.interpretation_export_socket_path = value;
        return true;
    }
    if (section == "interpretation_export" && key == "max_pending_bytes") {
        uint64_t v{};
        if (!parse_u64(value, v) ||
            v < 16 ||
            v > static_cast<uint64_t>(std::numeric_limits<std::size_t>::max())) {
            error = "invalid interpretation_export.max_pending_bytes";
            return false;
        }
        c.interpretation_export_max_pending_bytes = static_cast<std::size_t>(v);
        return true;
    }
    if (section == "interpretation_export" && key == "control_enabled") {
        if (!parse_bool(value, c.interpretation_control_enabled)) {
            error = "invalid interpretation_export.control_enabled";
            return false;
        }
        return true;
    }
    if (section == "interpretation_export" && key == "control_socket_path") {
        c.interpretation_control_socket_path = value;
        return true;
    }
    if (section == "interpretation_export" &&
        key == "control_max_pending_bytes") {
        uint64_t v{};
        if (!parse_u64(value, v) || v < 16 ||
            v > static_cast<uint64_t>(std::numeric_limits<std::size_t>::max())) {
            error = "invalid interpretation_export.control_max_pending_bytes";
            return false;
        }
        c.interpretation_control_max_pending_bytes = static_cast<std::size_t>(v);
        return true;
    }
    if (section == "interpretation_export" &&
        key == "replay_max_events") {
        uint64_t v{};
        if (!parse_u64(value, v) ||
            v > static_cast<uint64_t>(std::numeric_limits<std::size_t>::max())) {
            error = "invalid interpretation_export.replay_max_events";
            return false;
        }
        c.interpretation_replay_max_events = static_cast<std::size_t>(v);
        return true;
    }
    if (section == "interpretation_export" &&
        key == "replay_max_bytes") {
        uint64_t v{};
        if (!parse_u64(value, v) || v > static_cast<uint64_t>(
            std::numeric_limits<std::size_t>::max())) {
            error = "invalid interpretation_export.replay_max_bytes";
            return false;
        }
        c.interpretation_replay_max_bytes = static_cast<std::size_t>(v);
        return true;
    }
    if (section == "interpretation_export" && key == "replay_enabled") {
        if (!parse_bool(value, c.interpretation_replay_enabled)) {
            error = "invalid interpretation_export.replay_enabled";
            return false;
        }
        return true;
    }
    if (section == "interpretation_export" && key == "replay_socket_path") {
        c.interpretation_replay_socket_path = value;
        return true;
    }
    if (section == "interpretation_export" &&
        key == "replay_max_pending_bytes") {
        uint64_t v{};
        if (!parse_u64(value, v) || v < 16 ||
            v > static_cast<uint64_t>(std::numeric_limits<std::size_t>::max())) {
            error = "invalid interpretation_export.replay_max_pending_bytes";
            return false;
        }
        c.interpretation_replay_max_pending_bytes = static_cast<std::size_t>(v);
        return true;
    }
    if (section == "interpretation_export" && key == "capacity") {
        uint64_t v{};
        if (!parse_u64(value, v) || v < 2 ||
            v > static_cast<uint64_t>(std::numeric_limits<std::size_t>::max()) ||
            (v & (v - 1)) != 0) {
            error = "interpretation_export.capacity must be a power of two";
            return false;
        }
        c.interpretation_export_capacity = static_cast<std::size_t>(v);
        return true;
    }
    if (section == "interpretation_export" && key == "schema_version") {
        uint64_t v{};
        if (!parse_u64(value, v) || v != 2) {
            error = "unsupported interpretation_export.schema_version";
            return false;
        }
        c.interpretation_export_schema_version = static_cast<uint32_t>(v);
        return true;
    }
    if (section == "interpretation_export" &&
        key == "publish_events") {
        if (!parse_bool(value, c.interpretation_publish_events)) {
            error = "invalid interpretation_export.publish_events";
            return false;
        }
        return true;
    }
    if (section == "interpretation_export" &&
        key == "publish_normalized_events") {
        if (!parse_bool(value, c.interpretation_publish_normalized_events)) {
            error = "invalid interpretation_export.publish_normalized_events";
            return false;
        }
        c.interpretation_publish_events =
            c.interpretation_publish_events ||
            c.interpretation_publish_normalized_events;
        return true;
    }
    if (section == "interpretation_export" &&
        key == "publish_quality_records") {
        if (!parse_bool(value, c.interpretation_publish_quality_records)) {
            error = "invalid interpretation_export.publish_quality_records";
            return false;
        }
        return true;
    }
    if (section == "interpretation_export" &&
        key == "publish_control_records") {
        if (!parse_bool(value, c.interpretation_publish_control_records)) {
            error = "invalid interpretation_export.publish_control_records";
            return false;
        }
        return true;
    }
    if (section == "interpretation_export" && key == "publish_snapshots") {
        if (!parse_bool(value, c.interpretation_publish_snapshots)) {
            error = "invalid interpretation_export.publish_snapshots";
            return false;
        }
        return true;
    }
    if (section == "interpretation_export" && key == "fail_closed_on_overflow") {
        if (!parse_bool(value, c.interpretation_fail_closed_on_overflow) ||
            !c.interpretation_fail_closed_on_overflow) {
            error = "interpretation_export.fail_closed_on_overflow must be true";
            return false;
        }
        return true;
    }
    error = "unknown configuration key [" + section + "] " + key;
    return false;
}

} // namespace

bool load_runtime_config(const std::string &path, RuntimeConfig &config,
                         std::string &error) {
    std::ifstream input(path);
    if (!input) {
        error = "cannot open configuration: " + path;
        return false;
    }
    std::string line;
    std::string section;
    std::size_t line_number = 0;
    while (std::getline(input, line)) {
        ++line_number;
        line = trim(line);
        if (line.empty() || line.front() == '#' || line.front() == ';')
            continue;
        if (line.front() == '[' && line.back() == ']') {
            section = trim(line.substr(1, line.size() - 2));
            if (section.empty()) {
                error = "empty section at line " + std::to_string(line_number);
                return false;
            }
            continue;
        }
        const auto separator = line.find('=');
        if (section.empty() || separator == std::string::npos) {
            error = "invalid configuration line " + std::to_string(line_number);
            return false;
        }
        const std::string key = trim(line.substr(0, separator));
        std::string value = trim(line.substr(separator + 1));
        if (!value.empty() && value.front() == '"' && value.back() == '"')
            value = value.substr(1, value.size() - 2);
        if (key.empty() || !assign(section, key, value, config, error)) {
            error += " (line " + std::to_string(line_number) + ")";
            return false;
        }
    }
    if (config.mode == RuntimeConfig::Mode::REPLAY && config.pcap_path.empty()) {
        error = "engine.pcap_path is required in replay mode";
        return false;
    }
    if (config.mode == RuntimeConfig::Mode::LIVE &&
        config.multicast_group.empty()) {
        error = "moldudp.multicast_group is required in live mode";
        return false;
    }
    if (config.session.size() > 10) {
        error = "moldudp.session must not exceed 10 bytes";
        return false;
    }
    if (config.journal_path.empty() || config.snapshot_path.empty() ||
        config.metrics_bind.empty() || config.metrics_port == 0 ||
        config.journal_retention_segments == 0 ||
        config.snapshot_retention_count == 0) {
        error =
            "persistence and monitoring paths/retention values must be non-empty";
        return false;
    }
    if (config.mode == RuntimeConfig::Mode::LIVE &&
        (config.recovery_host.empty() || config.recovery_port == 0 ||
         config.recovery_username.empty() || config.recovery_password.empty())) {
        error = "live mode requires complete SoupTCP recovery credentials";
        return false;
    }
    if (config.recovery_buffer_enabled &&
        (config.mode != RuntimeConfig::Mode::LIVE || !config.stop_on_gap)) {
        error = "souptcp.buffer_enabled requires live mode and runtime.stop_on_gap";
        return false;
    }
    if (config.recovery_buffer_enabled &&
        (config.recovery_initial_backoff_ms > config.recovery_max_backoff_ms ||
         config.recovery_initial_backoff_ms > config.recovery_max_elapsed_ms)) {
        error = "invalid SoupTCP retry backoff or elapsed-time bounds";
        return false;
    }
    if (config.journal_rotate_bytes != 0 && config.journal_rotate_bytes < 4096) {
        error = "persistence.journal_rotate_bytes must be zero or at least 4096";
        return false;
    }
    if (config.persistence_backend ==
            RuntimeConfig::PersistenceBackend::PORTABLE_V3_V2 &&
        config.journal_rotate_bytes != 0) {
        error = "portable_v3_v2 does not support journal rotation yet";
        return false;
    }
    if ((config.interpretation_export_transport != "spsc" &&
         config.interpretation_export_transport != "unix_stream") ||
        ((config.interpretation_export_transport == "spsc") !=
         (config.interpretation_export_mode == "in_process_spsc")) ||
        config.interpretation_export_overflow_policy != "mark_invalid" ||
        config.interpretation_export_capacity < 2 ||
        (config.interpretation_export_capacity &
         (config.interpretation_export_capacity - 1)) != 0 ||
        config.interpretation_export_schema_version != 2 ||
        !config.interpretation_fail_closed_on_overflow) {
        error = "invalid interpretation export configuration";
        return false;
    }
    if (config.interpretation_export_enabled &&
        config.interpretation_export_transport == "unix_stream" &&
        (config.interpretation_export_socket_path.empty() ||
         !config.interpretation_publish_snapshots)) {
        error = "unix_stream export requires socket_path and publish_snapshots=true";
        return false;
    }
    if (config.interpretation_control_enabled &&
        (!config.interpretation_export_enabled ||
         config.interpretation_export_transport != "unix_stream" ||
         config.interpretation_control_socket_path.empty() ||
         !config.interpretation_publish_snapshots)) {
        error = "interpretation control requires enabled unix_stream export, "
                "control_socket_path, and publish_snapshots=true";
        return false;
    }
    const bool replay_configured =
        config.interpretation_replay_max_events != 0 ||
        config.interpretation_replay_max_bytes != 0;
    if (replay_configured &&
        (config.interpretation_replay_max_events == 0 ||
         config.interpretation_replay_max_bytes < 16 ||
         !config.interpretation_export_enabled ||
         config.interpretation_export_transport != "unix_stream" ||
         !config.interpretation_publish_snapshots)) {
        error = "interpretation replay requires enabled unix_stream export, "
                "publish_snapshots=true, and non-zero event/byte bounds";
        return false;
    }
    if (config.interpretation_replay_enabled &&
        (!replay_configured ||
         config.interpretation_replay_socket_path.empty() ||
         config.interpretation_replay_max_pending_bytes < 16 ||
         !config.interpretation_export_enabled ||
         config.interpretation_export_transport != "unix_stream" ||
         !config.interpretation_publish_snapshots)) {
        error = "interpretation replay endpoint requires enabled unix_stream "
                "export, snapshots, socket path, and non-zero retention bounds";
        return false;
    }
    return true;
}

} // namespace app
