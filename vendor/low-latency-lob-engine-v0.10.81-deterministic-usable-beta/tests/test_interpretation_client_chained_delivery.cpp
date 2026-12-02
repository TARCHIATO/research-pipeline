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

#ifndef _WIN32
#include <unistd.h>
#endif

#include "app/InterpretationClientConfig.h"
#include "app/InterpretationClientRuntime.h"
#include "core/InterpretationDeliveryCatalogChainAuthority.h"
#include "core/InterpretationDeliveryFile.h"
#include "core/InterpretationDeliverySegmentBootstrap.h"
#include "core/InterpretationDeliverySegmentRotation.h"

namespace {

using namespace core::interpretation;
using namespace lob::domain;

struct Paths final {
    std::filesystem::path config;
    std::string delivery;
    std::string catalogs;
    std::string chain;
    std::string legacy;
    std::string socket_prefix;
};

Paths paths_for(const char* label) {
#ifndef _WIN32
    const auto pid = static_cast<unsigned long long>(::getpid());
#else
    const auto pid = 0ULL;
#endif
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    const auto root =
        (std::filesystem::temp_directory_path() /
         (std::string("lob_client_chain_") + label + "_" +
          std::to_string(pid) + "_" + std::to_string(nonce))).string();
    return {root + ".conf", root + ".delivery", root + ".catalogs",
            root + ".chain", root + ".legacy", root + ".socket"};
}

std::string segment_path(const Paths& paths, std::uint64_t index) {
    const auto value = SegmentedInterpretationDelivery::segment_path(
        paths.delivery, index);
    assert(value);
    return *value;
}

std::string catalog_path(
    const Paths& paths, std::uint64_t epoch, std::uint64_t generation) {
    const auto value =
        InterpretationDeliveryCatalogChainAuthority::catalog_artifact_path(
            paths.catalogs, epoch, generation);
    assert(value);
    return *value;
}

void cleanup(const Paths& paths) {
    std::filesystem::remove(paths.config);
    for (std::uint64_t index = 0; index != 4; ++index)
        std::filesystem::remove(segment_path(paths, index));
    for (std::uint64_t epoch = 0; epoch != 3; ++epoch) {
        for (std::uint64_t generation = 1; generation != 6; ++generation) {
            const auto path = catalog_path(paths, epoch, generation);
            std::filesystem::remove(path);
            std::filesystem::remove(path + ".tmp");
        }
    }
    std::filesystem::remove(
        paths.delivery + InterpretationDeliverySegmentRotation::guard_suffix);
    for (const auto& path : {paths.chain, paths.legacy}) {
        std::filesystem::remove(path);
        std::filesystem::remove(path + ".tmp");
        std::filesystem::remove(path + ".bak.1");
        std::filesystem::remove(path + ".bak.2");
        std::filesystem::remove(path + ".bak.3");
    }
}

SourceIdentity source() {
    const auto session = SessionId::from_text("CLCHAIN001");
    assert(session);
    return {FeedId{19}, ChannelId{43}, *session, TradingDay{20261008}};
}

InterpretationDeliveryRecord live(std::uint64_t sequence) {
    InterpretationDeliveryRecord value{};
    value.type = DeliveryRecordType::LiveEvent;
    value.event.kinetic_sequence = sequence;
    value.event.record_type = static_cast<std::uint8_t>(
        core::InterpretationRecordType::Quality);
    value.event.event_type = 0xff;
    value.event.flags = static_cast<std::uint32_t>(
        core::InterpretationEventFlag::QualityRecord);
    value.event.feed_id = source().feed_id;
    value.event.channel_id = source().channel_id;
    value.event.session_id = source().session_id;
    value.event.trading_day = source().trading_day;
    value.event.validity = value.event.validity_before =
        value.event.validity_after =
            static_cast<std::uint8_t>(StateValidity::Valid);
    return value;
}

void write_config(
    const Paths& paths, const std::string& legacy = {},
    std::uint64_t rotation_bytes = 0) {
    std::ofstream output(paths.config);
    assert(output);
    output << "[client]\n"
           << "data_socket_path = " << paths.socket_prefix << ".data\n"
           << "control_socket_path = " << paths.socket_prefix << ".control\n"
           << "replay_socket_path = " << paths.socket_prefix << ".replay\n"
              "poll_timeout_ms = 0\n"
              "[output]\n"
              "idle_sleep_ms = 0\n"
              "status_interval_ms = 1\n"
           << "delivery_segment_base_path = " << paths.delivery << '\n'
           << "delivery_catalog_base_path = " << paths.catalogs << '\n'
           << "delivery_catalog_chain_path = " << paths.chain << '\n'
           << "delivery_catalog_chain_legacy_catalog_path = " << legacy << '\n'
           << "delivery_catalog_chain_retention = 3\n"
              "delivery_segment_catalog_maximum_segments = 2\n"
           << "delivery_segment_rotation_bytes = " << rotation_bytes << '\n'
           << "delivery_segment_rotation_retry_ms = 2\n"
              "delivery_segment_rotation_admission_timeout_ms = 50\n"
              "delivery_maximum_file_bytes = 1048576\n"
              "delivery_maximum_record_bytes = 65536\n"
              "delivery_sync_mode = full\n";
}

int run_once(const app::InterpretationClientConfig& config) {
    std::atomic_uint32_t checks{0};
    const auto stopped = [&] {
        return checks.fetch_add(1, std::memory_order_relaxed) != 0;
    };
    return app::run_interpretation_client(config, stopped);
}

app::InterpretationClientConfig load(const Paths& paths) {
    app::InterpretationClientConfig config;
    std::string error;
    assert(app::load_interpretation_client_config(
        paths.config.string(), config, error));
    return config;
}

void test_fresh_chain_startup_rotation_and_recovery() {
    const auto paths = paths_for("fresh");
    cleanup(paths);
    write_config(paths, {}, 80);
    const auto config = load(paths);
    assert(config.delivery_segment_catalog_path.empty());
    assert(config.delivery_catalog_base_path == paths.catalogs);
    assert(config.delivery_catalog_chain_path == paths.chain);
    assert(config.delivery_catalog_chain_retention == 3);
    assert(config.delivery_segment_catalog_maximum_segments == 2);
    assert(run_once(config) == 0);

    auto selected = InterpretationDeliveryCatalogChainAuthority::select_primary(
        paths.delivery, paths.catalogs, paths.chain);
    assert(selected);
    assert(selected.chain_identity->chain.generation == 1);
    assert(selected.active_segment_path == segment_path(paths, 0));
    {
        InterpretationDeliveryFileWriter writer(
            segment_path(paths, 0), {}, DeliveryFileSyncMode::Full);
        assert(writer.is_open());
        assert(writer.append(live(1)));
    }
    assert(run_once(config) == 0);
    selected = InterpretationDeliveryCatalogChainAuthority::select_primary(
        paths.delivery, paths.catalogs, paths.chain);
    assert(selected);
    assert(selected.chain_identity->chain.generation == 2);
    assert(selected.chain_identity->chain.active_catalog_generation == 2);
    assert(selected.chain_identity->chain.active_segment_count == 2);
    assert(selected.active_segment_path == segment_path(paths, 1));
    assert(selected.catalog_identities.back().catalog.segments.front()
               .record_count == 1);
    {
        InterpretationDeliveryFileWriter writer(
            segment_path(paths, 1), {}, DeliveryFileSyncMode::Full);
        assert(writer.is_open());
        assert(writer.append(live(2)));
    }
    assert(run_once(config) == 0);
    selected = InterpretationDeliveryCatalogChainAuthority::select_primary(
        paths.delivery, paths.catalogs, paths.chain);
    assert(selected);
    assert(selected.chain_identity->chain.generation == 3);
    assert(selected.chain_identity->chain.active_epoch_index == 1);
    assert(selected.chain_identity->chain.active_segment_count == 1);
    assert(selected.catalog_identities.size() == 2);
    assert(selected.active_segment_path == segment_path(paths, 2));
    cleanup(paths);
}

void test_runtime_migrates_explicit_standalone_authority() {
    const auto paths = paths_for("migration");
    cleanup(paths);
    const auto standalone = InterpretationDeliverySegmentBootstrap::initialize(
        paths.delivery, paths.legacy, 2);
    assert(standalone);
    {
        InterpretationDeliveryFileWriter writer(
            standalone.active_path, {}, DeliveryFileSyncMode::Full);
        assert(writer.is_open());
        assert(writer.append(live(100)));
    }
    const auto legacy_before =
        InterpretationDeliverySegmentCatalogFile::restore_identity(
            paths.legacy);
    assert(legacy_before);
    write_config(paths, paths.legacy);
    const auto config = load(paths);
    assert(config.delivery_catalog_chain_legacy_catalog_path == paths.legacy);
    assert(run_once(config) == 0);
    const auto selected =
        InterpretationDeliveryCatalogChainAuthority::select_primary(
            paths.delivery, paths.catalogs, paths.chain);
    assert(selected);
    assert(selected.observed_active->record_count == 1);
    assert(selected.observed_active->last_kinetic_sequence == 100);
    assert(InterpretationDeliverySegmentCatalogFile::restore_identity(
               paths.legacy) == legacy_before);
    cleanup(paths);
}

void expect_invalid(const std::string& body, const char* message) {
    const auto paths = paths_for("invalid");
    cleanup(paths);
    {
        std::ofstream output(paths.config);
        output << "[output]\n" << body;
    }
    app::InterpretationClientConfig config;
    std::string error;
    assert(!app::load_interpretation_client_config(
        paths.config.string(), config, error));
    assert(error.find(message) != std::string::npos);
    cleanup(paths);
}

void test_invalid_chain_configuration_is_rejected() {
    expect_invalid(
        "delivery_segment_base_path = /tmp/segments\n"
        "delivery_catalog_base_path = /tmp/catalogs\n",
        "both catalog base and chain");
    expect_invalid(
        "delivery_segment_base_path = /tmp/segments\n"
        "delivery_segment_catalog_path = /tmp/catalog\n"
        "delivery_catalog_base_path = /tmp/catalogs\n"
        "delivery_catalog_chain_path = /tmp/chain\n",
        "mutually exclusive");
    expect_invalid(
        "delivery_catalog_chain_legacy_catalog_path = /tmp/legacy\n",
        "legacy catalog migration");
    expect_invalid(
        "delivery_segment_base_path = /tmp/segments\n"
        "delivery_catalog_base_path = /tmp/catalogs\n"
        "delivery_catalog_chain_path = /tmp/chain\n"
        "delivery_catalog_chain_retention = 65\n",
        "retention");
    expect_invalid(
        "delivery_segment_base_path = /tmp/segments\n"
        "delivery_catalog_base_path = /tmp/catalogs\n"
        "delivery_catalog_chain_path = /tmp/chain\n"
        "delivery_segment_catalog_maximum_segments = 1\n",
        "maximum_segments");
}

}  // namespace

int main() {
    test_fresh_chain_startup_rotation_and_recovery();
    test_runtime_migrates_explicit_standalone_authority();
    test_invalid_chain_configuration_is_rejected();
    return 0;
}
