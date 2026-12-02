#include "app/InterpretationClientConfig.h"

#include <cctype>
#include <charconv>
#include <fstream>
#include <limits>
#include <utility>

namespace app {
namespace {

std::string trim(std::string value) {
    const auto not_space = [](unsigned char byte) {
        return !std::isspace(byte);
    };
    while (!value.empty() &&
           !not_space(static_cast<unsigned char>(value.front())))
        value.erase(value.begin());
    while (!value.empty() &&
           !not_space(static_cast<unsigned char>(value.back())))
        value.pop_back();
    return value;
}

bool parse_u64(const std::string& text, std::uint64_t& value) {
    const auto result = std::from_chars(
        text.data(), text.data() + text.size(), value);
    return result.ec == std::errc{} &&
           result.ptr == text.data() + text.size();
}

bool parse_bool(const std::string& text, bool& value) {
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

bool parse_sync_mode(const std::string& text,
                     InterpretationClientFileSyncMode& value) {
    if (text == "none") value = InterpretationClientFileSyncMode::None;
    else if (text == "data") value = InterpretationClientFileSyncMode::Data;
    else if (text == "full") value = InterpretationClientFileSyncMode::Full;
    else return false;
    return true;
}

template <typename Value>
bool assign_unsigned(const std::string& text, Value& destination,
                     std::uint64_t minimum, std::string& error,
                     const char* name) {
    std::uint64_t value = 0;
    if (!parse_u64(text, value) || value < minimum ||
        value > static_cast<std::uint64_t>(
            std::numeric_limits<Value>::max())) {
        error = std::string("invalid ") + name;
        return false;
    }
    destination = static_cast<Value>(value);
    return true;
}

bool assign(const std::string& section, const std::string& key,
            const std::string& value, InterpretationClientConfig& config,
            std::string& error) {
    if (section == "client" && key == "data_socket_path") {
        config.data_socket_path = value;
        return true;
    }
    if (section == "client" && key == "control_socket_path") {
        config.control_socket_path = value;
        return true;
    }
    if (section == "client" && key == "replay_socket_path") {
        config.replay_socket_path = value;
        return true;
    }
    if (section == "client" && key == "require_snapshot_before_events") {
        if (!parse_bool(value, config.require_snapshot_before_events)) {
            error = "invalid client.require_snapshot_before_events";
            return false;
        }
        return true;
    }
    if (section == "client" && key == "maximum_stream_buffer_bytes")
        return assign_unsigned(value, config.maximum_stream_buffer_bytes, 16,
                               error, "client.maximum_stream_buffer_bytes");
    if (section == "client" && key == "maximum_replay_response_bytes")
        return assign_unsigned(value, config.maximum_replay_response_bytes, 16,
                               error, "client.maximum_replay_response_bytes");
    if (section == "client" && key == "maximum_replay_frames")
        return assign_unsigned(value, config.maximum_replay_frames, 1, error,
                               "client.maximum_replay_frames");
    if (section == "client" && key == "maximum_replay_bytes")
        return assign_unsigned(value, config.maximum_replay_bytes, 16, error,
                               "client.maximum_replay_bytes");
    if (section == "client" && key == "request_timeout_ms")
        return assign_unsigned(value, config.request_timeout_ms, 1, error,
                               "client.request_timeout_ms");
    if (section == "client" && key == "poll_timeout_ms")
        return assign_unsigned(value, config.poll_timeout_ms, 0, error,
                               "client.poll_timeout_ms");

    if (section == "reconnect" && key == "maximum_attempts")
        return assign_unsigned(value, config.reconnect_maximum_attempts, 1,
                               error, "reconnect.maximum_attempts");
    if (section == "reconnect" && key == "initial_backoff_ms")
        return assign_unsigned(value, config.reconnect_initial_backoff_ms, 1,
                               error, "reconnect.initial_backoff_ms");
    if (section == "reconnect" && key == "maximum_backoff_ms")
        return assign_unsigned(value, config.reconnect_maximum_backoff_ms, 1,
                               error, "reconnect.maximum_backoff_ms");
    if (section == "reconnect" && key == "maximum_elapsed_ms")
        return assign_unsigned(value, config.reconnect_maximum_elapsed_ms, 1,
                               error, "reconnect.maximum_elapsed_ms");

    if (section == "liveness" && key == "heartbeat_interval_ms")
        return assign_unsigned(value, config.heartbeat_interval_ms, 1, error,
                               "liveness.heartbeat_interval_ms");
    if (section == "liveness" && key == "heartbeat_timeout_ms")
        return assign_unsigned(value, config.heartbeat_timeout_ms, 1, error,
                               "liveness.heartbeat_timeout_ms");

    if (section == "output" && key == "idle_sleep_ms")
        return assign_unsigned(value, config.idle_sleep_ms, 0, error,
                               "output.idle_sleep_ms");
    if (section == "output" && key == "status_interval_ms")
        return assign_unsigned(value, config.status_interval_ms, 1, error,
                               "output.status_interval_ms");
    if (section == "output" && key == "prometheus_output_path") {
        config.prometheus_output_path = value;
        return true;
    }
    if (section == "output" && key == "delivery_file_path") {
        config.delivery_file_path = value;
        return true;
    }
    if (section == "output" && key == "delivery_segment_base_path") {
        config.delivery_segment_base_path = value;
        return true;
    }
    if (section == "output" && key == "delivery_segment_catalog_path") {
        config.delivery_segment_catalog_path = value;
        return true;
    }
    if (section == "output" && key ==
            "delivery_segment_catalog_retention")
        return assign_unsigned(
            value, config.delivery_segment_catalog_retention, 2, error,
            "output.delivery_segment_catalog_retention");
    if (section == "output" && key == "delivery_catalog_base_path") {
        config.delivery_catalog_base_path = value;
        return true;
    }
    if (section == "output" && key == "delivery_catalog_chain_path") {
        config.delivery_catalog_chain_path = value;
        return true;
    }
    if (section == "output" && key ==
            "delivery_catalog_chain_legacy_catalog_path") {
        config.delivery_catalog_chain_legacy_catalog_path = value;
        return true;
    }
    if (section == "output" && key == "delivery_catalog_chain_retention")
        return assign_unsigned(
            value, config.delivery_catalog_chain_retention, 2, error,
            "output.delivery_catalog_chain_retention");
    if (section == "output" && key ==
            "delivery_segment_catalog_maximum_segments")
        return assign_unsigned(
            value, config.delivery_segment_catalog_maximum_segments, 2, error,
            "output.delivery_segment_catalog_maximum_segments");
    if (section == "output" && key == "delivery_segment_rotation_bytes")
        return assign_unsigned(
            value, config.delivery_segment_rotation_bytes, 0, error,
            "output.delivery_segment_rotation_bytes");
    if (section == "output" && key ==
            "delivery_segment_rotation_retry_ms")
        return assign_unsigned(
            value, config.delivery_segment_rotation_retry_ms, 1, error,
            "output.delivery_segment_rotation_retry_ms");
    if (section == "output" && key ==
            "delivery_segment_rotation_admission_timeout_ms")
        return assign_unsigned(
            value, config.delivery_segment_rotation_admission_timeout_ms, 1,
            error,
            "output.delivery_segment_rotation_admission_timeout_ms");
    if (section == "output" && key == "delivery_queue_capacity")
        return assign_unsigned(value, config.delivery_queue_capacity, 2, error,
                               "output.delivery_queue_capacity");
    if (section == "output" && key ==
            "delivery_maximum_transaction_records")
        return assign_unsigned(
            value, config.delivery_maximum_transaction_records, 2, error,
            "output.delivery_maximum_transaction_records");
    if (section == "output" && key == "delivery_producer_wait_ms")
        return assign_unsigned(value, config.delivery_producer_wait_ms, 0,
                               error, "output.delivery_producer_wait_ms");
    if (section == "output" && key == "delivery_maximum_file_bytes")
        return assign_unsigned(value, config.delivery_maximum_file_bytes, 80,
                               error, "output.delivery_maximum_file_bytes");
    if (section == "output" && key == "delivery_maximum_record_bytes")
        return assign_unsigned(value, config.delivery_maximum_record_bytes, 80,
                               error, "output.delivery_maximum_record_bytes");
    if (section == "output" && key == "delivery_sync_mode") {
        if (!parse_sync_mode(value, config.delivery_sync_mode)) {
            error = "invalid output.delivery_sync_mode";
            return false;
        }
        return true;
    }
    if (section == "output" && key == "delivery_repair_incomplete_tail") {
        if (!parse_bool(value, config.delivery_repair_incomplete_tail)) {
            error = "invalid output.delivery_repair_incomplete_tail";
            return false;
        }
        return true;
    }
    if (section == "output" && key == "delivery_worker_idle_wait_ms")
        return assign_unsigned(value, config.delivery_worker_idle_wait_ms, 1,
                               error,
                               "output.delivery_worker_idle_wait_ms");
    error = "unknown configuration key [" + section + "] " + key;
    return false;
}

}  // namespace

bool load_interpretation_client_config(
    const std::string& path, InterpretationClientConfig& output,
    std::string& error) {
    InterpretationClientConfig config = output;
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
            error = "invalid configuration line " +
                    std::to_string(line_number);
            return false;
        }
        const auto key = trim(line.substr(0, separator));
        auto value = trim(line.substr(separator + 1));
        if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
            value = value.substr(1, value.size() - 2);
        if (key.empty() || !assign(section, key, value, config, error)) {
            error += " (line " + std::to_string(line_number) + ")";
            return false;
        }
    }
    if (config.data_socket_path.empty() || config.control_socket_path.empty() ||
        config.replay_socket_path.empty()) {
        error = "client socket paths must be non-empty";
        return false;
    }
    if (config.reconnect_initial_backoff_ms >
            config.reconnect_maximum_backoff_ms ||
        config.reconnect_initial_backoff_ms >
            config.reconnect_maximum_elapsed_ms) {
        error = "invalid reconnect backoff or elapsed-time bounds";
        return false;
    }
    if (config.maximum_replay_response_bytes > config.maximum_replay_bytes) {
        error = "client replay response bound exceeds consumer replay bytes";
        return false;
    }
    if (config.maximum_stream_buffer_bytes >
        std::numeric_limits<std::uint32_t>::max()) {
        error = "client stream buffer exceeds protocol addressable bound";
        return false;
    }
    if ((!config.delivery_file_path.empty() ||
         !config.delivery_segment_base_path.empty()) &&
        config.delivery_maximum_record_bytes >
            config.delivery_maximum_file_bytes) {
        error = "delivery record bound exceeds output file bound";
        return false;
    }
    const bool segment_base = !config.delivery_segment_base_path.empty();
    const bool standalone_catalog =
        !config.delivery_segment_catalog_path.empty();
    const bool chain_catalog_base =
        !config.delivery_catalog_base_path.empty();
    const bool chain_path = !config.delivery_catalog_chain_path.empty();
    const bool chained = chain_catalog_base || chain_path;
    if (chain_catalog_base != chain_path) {
        error = "chained delivery requires both catalog base and chain paths";
        return false;
    }
    if (standalone_catalog && chained) {
        error = "standalone and chained catalog authorities are mutually "
                "exclusive";
        return false;
    }
    if (segment_base != (standalone_catalog || chained)) {
        error = "segmented delivery requires both base and catalog authority "
                "paths";
        return false;
    }
    if (segment_base && !config.delivery_file_path.empty()) {
        error = "flat and segmented delivery outputs are mutually exclusive";
        return false;
    }
    if (standalone_catalog &&
        config.delivery_segment_catalog_retention > 64) {
        error = "delivery segment catalog retention exceeds 64";
        return false;
    }
    if (chained && config.delivery_catalog_chain_retention > 64) {
        error = "delivery catalog chain retention exceeds 64";
        return false;
    }
    if (!chained &&
        !config.delivery_catalog_chain_legacy_catalog_path.empty()) {
        error = "legacy catalog migration requires chained delivery";
        return false;
    }
    if (segment_base && config.delivery_sync_mode ==
            InterpretationClientFileSyncMode::None) {
        error = "segmented delivery requires data or full sync mode";
        return false;
    }
    if (segment_base && !config.delivery_repair_incomplete_tail) {
        error = "segmented delivery requires active-tail recovery";
        return false;
    }
    if (!segment_base && config.delivery_segment_rotation_bytes != 0) {
        error = "automatic rotation requires segmented delivery";
        return false;
    }
    if (segment_base && config.delivery_segment_rotation_bytes != 0 &&
        config.delivery_segment_rotation_bytes >
            config.delivery_maximum_file_bytes -
                config.delivery_maximum_record_bytes) {
        error = "delivery rotation threshold leaves insufficient record "
                "headroom";
        return false;
    }
    output = std::move(config);
    return true;
}

}  // namespace app
