#include <atomic>
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

#include "app/InterpretationClientConfig.h"
#include "app/InterpretationClientRuntime.h"
#include "core/InterpretationDeliveryFile.h"
#include "core/InterpretationDeliverySegmentAuthority.h"
#include "core/InterpretationDeliverySegmentRotation.h"

namespace {

void test_complete_configuration() {
    const auto directory = std::filesystem::temp_directory_path();
    const auto path = directory / "lob-interpretation-client-test.conf";
    const auto metrics = directory / "lob-interpretation-client-test.prom";
    const auto delivery = directory / "lob-interpretation-client-test.delivery";
    std::filesystem::remove(delivery);
    {
        std::ofstream output(path);
        output << "[client]\n"
                  "data_socket_path = /tmp/data.sock\n"
                  "control_socket_path = /tmp/control.sock\n"
                  "replay_socket_path = /tmp/replay.sock\n"
                  "require_snapshot_before_events = false\n"
                  "maximum_stream_buffer_bytes = 4096\n"
                  "maximum_replay_response_bytes = 8192\n"
                  "maximum_replay_frames = 32\n"
                  "maximum_replay_bytes = 16384\n"
                  "request_timeout_ms = 17\n"
                  "poll_timeout_ms = 0\n"
                  "[reconnect]\nmaximum_attempts = 2\n"
                  "initial_backoff_ms = 3\nmaximum_backoff_ms = 9\n"
                  "maximum_elapsed_ms = 30\n"
                  "[liveness]\nheartbeat_interval_ms = 11\n"
                  "heartbeat_timeout_ms = 7\n"
                  "[output]\nidle_sleep_ms = 0\nstatus_interval_ms = 1\n"
               << "prometheus_output_path = " << metrics.string() << '\n'
               << "delivery_file_path = " << delivery.string() << '\n'
               << "delivery_queue_capacity = 32\n"
                  "delivery_maximum_transaction_records = 16\n"
                  "delivery_producer_wait_ms = 23\n"
                  "delivery_maximum_file_bytes = 1048576\n"
                  "delivery_maximum_record_bytes = 65536\n"
                  "delivery_sync_mode = none\n"
                  "delivery_repair_incomplete_tail = true\n"
                  "delivery_worker_idle_wait_ms = 1\n";
    }
    app::InterpretationClientConfig config;
    std::string error;
    assert(app::load_interpretation_client_config(path.string(), config, error));
    assert(!config.require_snapshot_before_events);
    assert(config.maximum_stream_buffer_bytes == 4096);
    assert(config.maximum_replay_response_bytes == 8192);
    assert(config.maximum_replay_frames == 32);
    assert(config.maximum_replay_bytes == 16384);
    assert(config.request_timeout_ms == 17 && config.poll_timeout_ms == 0);
    assert(config.reconnect_maximum_attempts == 2);
    assert(config.reconnect_initial_backoff_ms == 3);
    assert(config.reconnect_maximum_backoff_ms == 9);
    assert(config.reconnect_maximum_elapsed_ms == 30);
    assert(config.heartbeat_interval_ms == 11);
    assert(config.heartbeat_timeout_ms == 7);
    assert(config.delivery_file_path == delivery.string());
    assert(config.delivery_queue_capacity == 32);
    assert(config.delivery_maximum_transaction_records == 16);
    assert(config.delivery_producer_wait_ms == 23);
    assert(config.delivery_sync_mode ==
           app::InterpretationClientFileSyncMode::None);
    assert(config.delivery_segment_rotation_bytes == 0);

    std::atomic_uint32_t checks{0};
    const auto stopped = [&] {
        return checks.fetch_add(1, std::memory_order_relaxed) != 0;
    };
    assert(app::run_interpretation_client(config, stopped) == 0);
    std::ifstream rendered(metrics);
    const std::string text((std::istreambuf_iterator<char>(rendered)), {});
    assert(text.find("lob_interpretation_client_connection_attempts_total 1") !=
           std::string::npos);
    assert(text.find("lob_interpretation_client_up 0") != std::string::npos);
    assert(text.find("lob_interpretation_client_delivery_queue_capacity 32") !=
           std::string::npos);
    assert(text.find(
        "lob_interpretation_client_delivery_rotation_policy_enabled 0") !=
        std::string::npos);
    assert(text.find(
        "lob_interpretation_client_delivery_rotation_policy_"
        "evaluations_total 1") != std::string::npos);
    assert(text.find(
        "lob_interpretation_client_delivery_rotation_policy_requests_total 0") !=
        std::string::npos);
    assert(text.find(
        "lob_interpretation_client_runtime_info{delivery_mode=\"flat_file\","
        "startup_outcome=\"delivery_opened\"} 1") != std::string::npos);
    assert(text.find(
        "lob_interpretation_client_runtime_terminal{reason=\"clean_stop\"} 1") !=
        std::string::npos);
    assert(text.find("lob_interpretation_client_runtime_exit_code 0") !=
           std::string::npos);
    const auto delivery_scan =
        core::interpretation::InterpretationDeliveryFileScanner::scan(
            delivery.string());
    assert(delivery_scan.status ==
           core::interpretation::DeliveryFileScanStatus::Complete);
    std::filesystem::remove(path);
    std::filesystem::remove(metrics);
    std::filesystem::remove(delivery);
}

void test_invalid_configuration_is_rejected() {
    const auto path = std::filesystem::temp_directory_path() /
        "lob-interpretation-client-invalid.conf";
    app::InterpretationClientConfig config;
    config.data_socket_path = "preserved-on-failure";
    std::string error;
    {
        std::ofstream output(path);
        output << "[reconnect]\ninitial_backoff_ms = 100\n"
                  "maximum_backoff_ms = 10\n";
    }
    assert(!app::load_interpretation_client_config(path.string(), config, error));
    assert(error.find("backoff") != std::string::npos);
    assert(config.data_socket_path == "preserved-on-failure");
    {
        std::ofstream output(path);
        output << "[client]\nunknown = value\n";
    }
    assert(!app::load_interpretation_client_config(path.string(), config, error));
    assert(error.find("unknown configuration key") != std::string::npos);
    config = {};
    {
        std::ofstream output(path);
        output << "[output]\ndelivery_file_path = /tmp/output.bin\n"
                  "delivery_queue_capacity = 4\n"
                  "delivery_maximum_transaction_records = 5\n";
    }
    assert(app::load_interpretation_client_config(path.string(), config, error));
    assert(config.delivery_maximum_transaction_records == 5);
    {
        std::ofstream output(path);
        output << "[output]\ndelivery_file_path = /tmp/output.bin\n"
                  "delivery_maximum_file_bytes = 100\n"
                  "delivery_maximum_record_bytes = 101\n";
    }
    assert(!app::load_interpretation_client_config(path.string(), config, error));
    assert(error.find("record bound") != std::string::npos);
    config = {};
    {
        std::ofstream output(path);
        output << "[output]\n"
                  "delivery_segment_base_path = /tmp/segments\n";
    }
    assert(!app::load_interpretation_client_config(path.string(), config, error));
    assert(error.find("both base and catalog") != std::string::npos);
    config = {};
    {
        std::ofstream output(path);
        output << "[output]\n"
                  "delivery_file_path = /tmp/flat\n"
                  "delivery_segment_base_path = /tmp/segments\n"
                  "delivery_segment_catalog_path = /tmp/catalog\n";
    }
    assert(!app::load_interpretation_client_config(path.string(), config, error));
    assert(error.find("mutually exclusive") != std::string::npos);
    config = {};
    {
        std::ofstream output(path);
        output << "[output]\n"
                  "delivery_segment_base_path = /tmp/segments\n"
                  "delivery_segment_catalog_path = /tmp/catalog\n"
                  "delivery_segment_catalog_retention = 65\n";
    }
    assert(!app::load_interpretation_client_config(path.string(), config, error));
    assert(error.find("retention") != std::string::npos);
    config = {};
    {
        std::ofstream output(path);
        output << "[output]\n"
                  "delivery_segment_base_path = /tmp/segments\n"
                  "delivery_segment_catalog_path = /tmp/catalog\n"
                  "delivery_sync_mode = none\n";
    }
    assert(!app::load_interpretation_client_config(path.string(), config, error));
    assert(error.find("sync mode") != std::string::npos);
    config = {};
    {
        std::ofstream output(path);
        output << "[output]\n"
                  "delivery_file_path = /tmp/flat\n"
                  "delivery_segment_rotation_bytes = 4096\n";
    }
    assert(!app::load_interpretation_client_config(path.string(), config, error));
    assert(error.find("requires segmented") != std::string::npos);
    config = {};
    {
        std::ofstream output(path);
        output << "[output]\n"
                  "delivery_segment_base_path = /tmp/segments\n"
                  "delivery_segment_catalog_path = /tmp/catalog\n"
                  "delivery_maximum_file_bytes = 100\n"
                  "delivery_maximum_record_bytes = 80\n"
                  "delivery_segment_rotation_bytes = 21\n";
    }
    assert(!app::load_interpretation_client_config(path.string(), config, error));
    assert(error.find("headroom") != std::string::npos);
    std::filesystem::remove(path);
}

void test_segmented_delivery_startup_is_idempotent() {
    const auto directory = std::filesystem::temp_directory_path();
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    const auto prefix = "lob-interpretation-segmented-" +
        std::to_string(nonce);
    const auto path = directory / (prefix + ".conf");
    const auto base = (directory / prefix).string();
    const auto catalog = base + ".catalog";
    const auto segment =
        core::interpretation::SegmentedInterpretationDelivery::segment_path(
            base, 0);
    assert(segment);
    std::filesystem::remove(*segment);
    std::filesystem::remove(catalog);
    std::filesystem::remove(catalog + ".tmp");
    std::filesystem::remove(base +
        core::interpretation::InterpretationDeliverySegmentRotation::
            guard_suffix);
    {
        std::ofstream output(path);
        output << "[client]\n"
                  "data_socket_path = /tmp/missing-data.sock\n"
                  "control_socket_path = /tmp/missing-control.sock\n"
                  "replay_socket_path = /tmp/missing-replay.sock\n"
                  "poll_timeout_ms = 0\n"
                  "[output]\n"
                  "idle_sleep_ms = 0\n"
                  "status_interval_ms = 1\n"
               << "delivery_segment_base_path = " << base << '\n'
               << "delivery_segment_catalog_path = " << catalog << '\n'
               << "delivery_segment_catalog_retention = 3\n"
                  "delivery_sync_mode = data\n";
    }
    app::InterpretationClientConfig config;
    std::string error;
    assert(app::load_interpretation_client_config(path.string(), config, error));
    assert(config.delivery_file_path.empty());
    assert(config.delivery_segment_base_path == base);
    assert(config.delivery_segment_catalog_path == catalog);
    assert(config.delivery_segment_catalog_retention == 3);
    for (int run = 0; run != 2; ++run) {
        std::atomic_uint32_t checks{0};
        const auto stopped = [&] {
            return checks.fetch_add(1, std::memory_order_relaxed) != 0;
        };
        assert(app::run_interpretation_client(config, stopped) == 0);
        const auto selected = core::interpretation::
            InterpretationDeliverySegmentAuthority::select_primary(
                base, catalog);
        assert(selected);
        assert(selected.catalog_identity->catalog.generation == 1);
        assert(selected.observed_active->record_count == 0);
        assert(selected.active_path == *segment);
        if (run == 0) {
            const auto session =
                lob::domain::SessionId::from_text("CLISTART01");
            assert(session);
            core::interpretation::InterpretationDeliveryRecord begin{};
            begin.type = core::interpretation::
                DeliveryRecordType::SnapshotBegin;
            begin.transaction_id = 91;
            begin.snapshot_header.source = {
                lob::domain::FeedId{16}, lob::domain::ChannelId{32},
                *session, lob::domain::TradingDay{20261005}};
            begin.snapshot_header.validity =
                lob::domain::StateValidity::Valid;
            core::interpretation::InterpretationDeliveryFileWriter writer(
                *segment, {},
                core::interpretation::DeliveryFileSyncMode::Full);
            assert(writer.is_open());
            assert(writer.append(begin));
        }
    }
    std::filesystem::remove(path);
    std::filesystem::remove(*segment);
    std::filesystem::remove(catalog);
    std::filesystem::remove(catalog + ".bak.1");
    std::filesystem::remove(catalog + ".bak.2");
    std::filesystem::remove(catalog + ".bak.3");
    std::filesystem::remove(base +
        core::interpretation::InterpretationDeliverySegmentRotation::
            guard_suffix);
}

void test_segmented_delivery_rotates_automatically() {
    using namespace core::interpretation;
    using namespace lob::domain;
    const auto directory = std::filesystem::temp_directory_path();
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    const auto prefix = "lob-interpretation-auto-rotation-" +
        std::to_string(nonce);
    const auto path = directory / (prefix + ".conf");
    const auto base = (directory / prefix).string();
    const auto catalog = base + ".catalog";
    const auto segment0 = SegmentedInterpretationDelivery::segment_path(base, 0);
    const auto segment1 = SegmentedInterpretationDelivery::segment_path(base, 1);
    assert(segment0 && segment1);
    std::filesystem::remove(*segment0);
    std::filesystem::remove(*segment1);
    std::filesystem::remove(catalog);
    std::filesystem::remove(catalog + ".tmp");
    std::filesystem::remove(base +
        InterpretationDeliverySegmentRotation::guard_suffix);
    {
        std::ofstream output(path);
        output << "[client]\n"
                  "data_socket_path = /tmp/missing-auto-data.sock\n"
                  "control_socket_path = /tmp/missing-auto-control.sock\n"
                  "replay_socket_path = /tmp/missing-auto-replay.sock\n"
                  "poll_timeout_ms = 0\n"
                  "[output]\n"
                  "idle_sleep_ms = 0\n"
                  "status_interval_ms = 1\n"
               << "delivery_segment_base_path = " << base << '\n'
               << "delivery_segment_catalog_path = " << catalog << '\n'
               << "delivery_segment_catalog_retention = 2\n"
                  "delivery_segment_rotation_bytes = 80\n"
                  "delivery_segment_rotation_retry_ms = 2\n"
                  "delivery_segment_rotation_admission_timeout_ms = 50\n"
                  "delivery_maximum_file_bytes = 1048576\n"
                  "delivery_maximum_record_bytes = 65536\n"
                  "delivery_sync_mode = full\n";
    }
    app::InterpretationClientConfig config;
    std::string error;
    assert(app::load_interpretation_client_config(path.string(), config, error));
    assert(config.delivery_segment_rotation_bytes == 80);
    assert(config.delivery_segment_rotation_retry_ms == 2);
    assert(config.delivery_segment_rotation_admission_timeout_ms == 50);

    auto run_once = [&] {
        std::atomic_uint32_t checks{0};
        const auto stopped = [&] {
            return checks.fetch_add(1, std::memory_order_relaxed) != 0;
        };
        return app::run_interpretation_client(config, stopped);
    };
    assert(run_once() == 0);

    const auto session = SessionId::from_text("AUTOROT001");
    assert(session);
    InterpretationDeliveryRecord record{};
    record.type = DeliveryRecordType::LiveEvent;
    record.event.kinetic_sequence = 1;
    record.event.record_type = static_cast<std::uint8_t>(
        core::InterpretationRecordType::Quality);
    record.event.event_type = 0xff;
    record.event.flags = static_cast<std::uint32_t>(
        core::InterpretationEventFlag::QualityRecord);
    record.event.feed_id = FeedId{1};
    record.event.channel_id = ChannelId{1};
    record.event.session_id = *session;
    record.event.trading_day = TradingDay{20261005};
    record.event.validity = record.event.validity_before =
        record.event.validity_after =
            static_cast<std::uint8_t>(StateValidity::Valid);
    {
        InterpretationDeliveryFileWriter writer(
            *segment0, {}, DeliveryFileSyncMode::Full);
        assert(writer.is_open());
        assert(writer.append(record));
    }

    assert(run_once() == 0);
    const auto selected = InterpretationDeliverySegmentAuthority::select_primary(
        base, catalog);
    assert(selected);
    assert(selected.catalog_identity->catalog.generation == 2);
    assert(selected.catalog_identity->catalog.segments.size() == 2);
    assert(selected.catalog_identity->catalog.segments.front().record_count == 1);
    assert(selected.active_path == *segment1);
    assert(selected.observed_active->record_count == 0);

    std::filesystem::remove(path);
    std::filesystem::remove(*segment0);
    std::filesystem::remove(*segment1);
    std::filesystem::remove(catalog);
    std::filesystem::remove(catalog + ".bak.1");
    std::filesystem::remove(catalog + ".bak.2");
    std::filesystem::remove(base +
        InterpretationDeliverySegmentRotation::guard_suffix);
}

}  // namespace

int main() {
    test_complete_configuration();
    test_invalid_configuration_is_rejected();
    test_segmented_delivery_startup_is_idempotent();
    test_segmented_delivery_rotates_automatically();
    return 0;
}
