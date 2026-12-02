#ifdef NDEBUG
#undef NDEBUG
#endif

#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

#include "app/InterpretationClientRuntime.h"
#include "core/InterpretationDeliveryCatalogChainAuthority.h"
#include "core/InterpretationDeliveryCatalogChainBootstrap.h"
#include "core/InterpretationDeliveryFile.h"
#include "core/InterpretationDeliverySegmentRotation.h"
#include "core/PersistenceBoundaryObserver.h"

namespace {

using namespace core;
using namespace core::interpretation;
using namespace lob::domain;

struct Paths final {
    std::string root;
    std::string delivery;
    std::string catalogs;
    std::string chain;
    std::string metrics;
};

Paths paths_for(const char* label) {
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    const auto root =
        (std::filesystem::temp_directory_path() /
         (std::string("lob_client_operability_") + label + "_" +
          std::to_string(nonce))).string();
    return {root, root + ".delivery", root + ".catalogs",
            root + ".chain", root + ".prom"};
}

std::string segment_path(const Paths& paths, std::uint64_t index) {
    const auto value = SegmentedInterpretationDelivery::segment_path(
        paths.delivery, index);
    assert(value);
    return *value;
}

std::string catalog_path(
    const Paths& paths, std::uint64_t epoch,
    std::uint64_t generation) {
    const auto value =
        InterpretationDeliveryCatalogChainAuthority::catalog_artifact_path(
            paths.catalogs, epoch, generation);
    assert(value);
    return *value;
}

void cleanup(const Paths& paths) {
    for (std::uint64_t index = 0; index != 4; ++index)
        std::filesystem::remove(segment_path(paths, index));
    for (std::uint64_t epoch = 0; epoch != 3; ++epoch) {
        for (std::uint64_t generation = 1; generation != 5; ++generation) {
            const auto path = catalog_path(paths, epoch, generation);
            std::filesystem::remove(path);
            std::filesystem::remove(path + ".tmp");
            std::filesystem::remove(path + ".bak.1");
            std::filesystem::remove(path + ".bak.2");
        }
    }
    std::filesystem::remove(
        paths.delivery + InterpretationDeliverySegmentRotation::guard_suffix);
    std::filesystem::remove(paths.chain);
    std::filesystem::remove(paths.chain + ".tmp");
    std::filesystem::remove(paths.chain + ".bak.1");
    std::filesystem::remove(paths.chain + ".bak.2");
    std::filesystem::remove(paths.metrics);
    std::filesystem::remove(paths.root);
}

DeliveryCatalogChainVerificationLimits limits() {
    DeliveryCatalogChainVerificationLimits result;
    result.catalog.delivery.maximum_segments = 2;
    result.catalog.delivery.maximum_segment_bytes = 1u << 20;
    result.catalog.delivery.file.maximum_file_bytes = 1u << 20;
    result.catalog.delivery.file.record.maximum_record_bytes = 1u << 16;
    return result;
}

app::InterpretationClientConfig base_config(const Paths& paths) {
    app::InterpretationClientConfig config;
    config.data_socket_path = paths.root + ".missing-data";
    config.control_socket_path = paths.root + ".missing-control";
    config.replay_socket_path = paths.root + ".missing-replay";
    config.poll_timeout_ms = 0;
    config.idle_sleep_ms = 0;
    config.status_interval_ms = 1;
    config.prometheus_output_path = paths.metrics;
    return config;
}

app::InterpretationClientConfig chained_config(const Paths& paths) {
    auto config = base_config(paths);
    config.delivery_segment_base_path = paths.delivery;
    config.delivery_catalog_base_path = paths.catalogs;
    config.delivery_catalog_chain_path = paths.chain;
    config.delivery_catalog_chain_retention = 2;
    config.delivery_segment_catalog_maximum_segments = 2;
    config.delivery_segment_rotation_bytes = 80;
    config.delivery_segment_rotation_retry_ms = 1;
    config.delivery_segment_rotation_admission_timeout_ms = 100;
    config.delivery_maximum_file_bytes = 1u << 20;
    config.delivery_maximum_record_bytes = 1u << 16;
    config.delivery_sync_mode = app::InterpretationClientFileSyncMode::Full;
    return config;
}

int run_bounded(
    const app::InterpretationClientConfig& config,
    IPersistenceBoundaryObserver* observer = nullptr,
    std::uint32_t limit = 8) {
    std::atomic_uint32_t checks{0};
    const auto stop = [&] {
        return checks.fetch_add(1, std::memory_order_relaxed) >= limit;
    };
    return app::run_interpretation_client(config, stop, {observer});
}

std::string read_metrics(const std::string& path) {
    std::ifstream input(path);
    assert(input);
    return {(std::istreambuf_iterator<char>(input)), {}};
}

void require_metric(const std::string& text, const std::string& value) {
    assert(text.find(value) != std::string::npos);
}

InterpretationDeliveryRecord live() {
    const auto session = SessionId::from_text("CLIOPS0001");
    assert(session);
    InterpretationDeliveryRecord value{};
    value.type = DeliveryRecordType::LiveEvent;
    value.event.kinetic_sequence = 1;
    value.event.record_type = static_cast<std::uint8_t>(
        InterpretationRecordType::Quality);
    value.event.event_type = 0xff;
    value.event.flags = static_cast<std::uint32_t>(
        InterpretationEventFlag::QualityRecord);
    value.event.feed_id = FeedId{20};
    value.event.channel_id = ChannelId{45};
    value.event.session_id = *session;
    value.event.trading_day = TradingDay{20261008};
    value.event.validity = value.event.validity_before =
        value.event.validity_after =
            static_cast<std::uint8_t>(StateValidity::Valid);
    return value;
}

class FailSuccessorCreate final : public IPersistenceBoundaryObserver {
public:
    void reached(PersistenceBoundary) noexcept override {}

    bool fail(PersistenceOperation operation) noexcept override {
        if (!triggered_ &&
            operation == PersistenceOperation::DeliverySuccessorCreate) {
            triggered_ = true;
            return true;
        }
        return false;
    }

    [[nodiscard]] bool triggered() const noexcept { return triggered_; }

private:
    bool triggered_ = false;
};

void test_startup_failure_publishes_terminal_evidence() {
    const auto paths = paths_for("startup_failure");
    cleanup(paths);
    {
        std::ofstream blocker(paths.root);
        assert(blocker);
        blocker << "not a directory";
    }
    auto config = chained_config(paths);
    config.delivery_segment_base_path = paths.root + "/delivery";
    config.delivery_catalog_base_path = paths.root + "/catalogs";
    config.delivery_catalog_chain_path = paths.root + "/chain";
    assert(run_bounded(config) == 4);
    const auto text = read_metrics(paths.metrics);
    require_metric(text, "lob_interpretation_client_up 0");
    require_metric(text, "lob_interpretation_client_ready 0");
    require_metric(
        text,
        "runtime_info{delivery_mode=\"chained\",startup_outcome=\""
        "chain_recovery_failed\"} 1");
    require_metric(
        text, "runtime_terminal{reason=\"chain_recovery_failed\"} 1");
    require_metric(text, "lob_interpretation_client_runtime_exit_code 4");
    cleanup(paths);
}

void test_reconnect_exhaustion_publishes_terminal_evidence() {
    const auto paths = paths_for("reconnect_exhausted");
    cleanup(paths);
    auto config = base_config(paths);
    config.reconnect_maximum_attempts = 1;
    config.reconnect_initial_backoff_ms = 1;
    config.reconnect_maximum_backoff_ms = 1;
    config.reconnect_maximum_elapsed_ms = 1;
    assert(run_bounded(config, nullptr, 100) == 2);
    const auto text = read_metrics(paths.metrics);
    require_metric(
        text, "runtime_info{delivery_mode=\"disabled\","
              "startup_outcome=\"not_configured\"} 1");
    require_metric(
        text, "runtime_terminal{reason=\"reconnect_exhausted\"} 1");
    require_metric(text, "lob_interpretation_client_runtime_exit_code 2");
    cleanup(paths);
}

void test_rotation_failure_publishes_route_and_authority() {
    const auto paths = paths_for("rotation_failure");
    cleanup(paths);
    const auto initialized = InterpretationDeliveryCatalogChainBootstrap::
        initialize(paths.delivery, paths.catalogs, paths.chain, {}, 2,
                   limits());
    assert(initialized);
    {
        InterpretationDeliveryFileWriter writer(
            initialized.selection->active_segment_path,
            limits().catalog.delivery.file, DeliveryFileSyncMode::Full);
        assert(writer.is_open());
        assert(writer.append(live()));
    }
    FailSuccessorCreate observer;
    assert(run_bounded(chained_config(paths), &observer) == 4);
    assert(observer.triggered());
    const auto text = read_metrics(paths.metrics);
    require_metric(
        text, "runtime_info{delivery_mode=\"chained\","
              "startup_outcome=\"chain_selected\"} 1");
    require_metric(
        text, "runtime_terminal{reason=\"delivery_rotation_failed\"} 1");
    require_metric(text, "lob_interpretation_client_runtime_exit_code 4");
    require_metric(
        text, "lob_interpretation_client_delivery_authority_generation 1");
    require_metric(
        text, "delivery_rotation_last_result{route=\"within_epoch\","
              "status=\"storage_rotation_failed\"} 1");
    cleanup(paths);
}

}  // namespace

int main() {
    test_startup_failure_publishes_terminal_evidence();
    test_reconnect_exhaustion_publishes_terminal_evidence();
    test_rotation_failure_publishes_route_and_authority();
    return 0;
}
