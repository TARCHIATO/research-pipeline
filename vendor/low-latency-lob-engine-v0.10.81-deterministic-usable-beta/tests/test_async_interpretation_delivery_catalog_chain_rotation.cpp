#ifdef NDEBUG
#undef NDEBUG
#endif

#include <cassert>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>

#ifndef _WIN32
#include <unistd.h>
#endif

#include "core/AsyncInterpretationDeliveryFileSink.h"
#include "core/InterpretationDeliveryCatalogChainAuthority.h"
#include "core/InterpretationDeliveryFile.h"

namespace {

using namespace core::interpretation;
using namespace lob::domain;

struct Paths final {
    std::string delivery;
    std::string catalogs;
    std::string chain;
};

Paths paths_for() {
#ifndef _WIN32
    const auto pid = static_cast<unsigned long long>(::getpid());
#else
    const auto pid = 0ULL;
#endif
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    const auto root =
        (std::filesystem::temp_directory_path() /
         ("lob_async_chain_rotation_" + std::to_string(pid) + "_" +
          std::to_string(nonce))).string();
    return {root + ".delivery", root + ".catalog", root + ".chain"};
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
    for (std::uint64_t index = 0; index != 5; ++index)
        std::filesystem::remove(segment_path(paths, index));
    for (std::uint64_t epoch = 0; epoch != 4; ++epoch) {
        for (std::uint64_t generation = 1; generation != 7; ++generation) {
            const auto path = catalog_path(paths, epoch, generation);
            std::filesystem::remove(path);
            std::filesystem::remove(path + ".tmp");
            std::filesystem::remove(path + ".bak.1");
        }
    }
    std::filesystem::remove(
        paths.delivery + InterpretationDeliverySegmentRotation::guard_suffix);
    std::filesystem::remove(paths.chain);
    std::filesystem::remove(paths.chain + ".tmp");
    std::filesystem::remove(paths.chain + ".bak.1");
    std::filesystem::remove(paths.chain + ".bak.2");
}

DeliveryCatalogChainVerificationLimits limits() {
    DeliveryCatalogChainVerificationLimits result;
    result.catalog.delivery.maximum_segments = 2;
    result.catalog.maximum_catalog_bytes =
        InterpretationDeliverySegmentCatalogCodec::header_size +
        2 * InterpretationDeliverySegmentCatalogCodec::descriptor_size +
        InterpretationDeliverySegmentCatalogCodec::footer_size;
    return result;
}

SourceIdentity source() {
    const auto session = SessionId::from_text("ASYNCCHN01");
    assert(session);
    return {FeedId{14}, ChannelId{29}, *session, TradingDay{20261008}};
}

InterpretationDeliveryRecord record(std::uint64_t sequence) {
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

core::InterpretationEvent event(std::uint64_t sequence) {
    return record(sequence).event;
}

DeliverySegmentDescriptor create_segment(
    const Paths& paths, std::uint64_t index, std::uint64_t sequence,
    DeliverySegmentState state,
    const lob::utils::Sha256::Digest& previous = {}) {
    {
        InterpretationDeliveryFileWriter writer(
            segment_path(paths, index), {}, DeliveryFileSyncMode::Full);
        assert(writer.is_open());
        assert(writer.append(record(sequence)));
    }
    const auto inspected = SegmentedInterpretationDelivery::inspect(
        segment_path(paths, index), index, state, previous);
    assert(inspected.status == SegmentedDeliveryStatus::Complete);
    assert(inspected.descriptor);
    return *inspected.descriptor;
}

DeliverySegmentCatalogIdentity publish_catalog(
    const std::string& path, DeliverySegmentCatalog catalog) {
    assert(InterpretationDeliverySegmentCatalogFile::write(
        path, catalog, 1, nullptr, limits().catalog));
    const auto restored =
        InterpretationDeliverySegmentCatalogFile::restore_identity(
            path, limits().catalog);
    assert(restored);
    return *restored;
}

void seed(const Paths& paths) {
    cleanup(paths);
    const auto historical_segment = create_segment(
        paths, 0, 100, DeliverySegmentState::Sealed);
    const auto active_segment = create_segment(
        paths, 1, 101, DeliverySegmentState::Active,
        historical_segment.content_digest);
    const auto historical = publish_catalog(
        catalog_path(paths, 0, 2), {2, {historical_segment}});
    const auto active = publish_catalog(
        catalog_path(paths, 1, 3), {3, {active_segment}});
    const DeliveryCatalogChain chain{
        5,
        {{0, 0, 1, 2, historical.artifact_digest, {}}},
        1,
        1,
        1,
        3,
        active.artifact_digest,
        historical.artifact_digest,
    };
    assert(InterpretationDeliveryCatalogChainFile::write(
        paths.chain, chain, 2, nullptr, limits().chain));
}

AsyncInterpretationDeliveryFileSink::Config sink_config(
    const Paths& paths) {
    AsyncInterpretationDeliveryFileSink::Config result;
    result.path = segment_path(paths, 1);
    result.queue = {8, 8};
    result.file.maximum_transaction_records = 8;
    result.sync_mode = DeliveryFileSyncMode::Full;
    result.initial_segment_catalog_segments = 1;
    result.segment_catalog_capacity = 2;
    return result;
}

bool wait_for(const auto& predicate) {
    for (std::size_t attempt = 0; attempt != 500; ++attempt) {
        if (predicate()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return predicate();
}

void test_capacity_routes_within_epoch_then_to_next_epoch() {
    const auto paths = paths_for();
    seed(paths);
    {
        const auto configuration = sink_config(paths);
        auto diagnostic_limits = limits();
        diagnostic_limits.catalog.delivery.file = configuration.file;
        const auto diagnostic =
            InterpretationDeliveryCatalogChainAuthority::select_primary(
                paths.delivery, paths.catalogs, paths.chain,
                diagnostic_limits);
        if (!diagnostic)
            std::cerr << "authority status="
                      << static_cast<unsigned>(diagnostic.status) << '\n';
        assert(diagnostic);
        AsyncInterpretationDeliveryFileSink sink(configuration);
        assert(sink.ready());
        assert(sink.persisted_records() == 1);

        const auto within = sink.rotate_chained_segment(
            paths.delivery, paths.catalogs, paths.chain, 2, limits());
        if (!within)
            std::cerr << "chain rotation status="
                      << static_cast<unsigned>(within.status)
                      << " failed=" << sink.failed()
                      << " ready=" << sink.ready() << '\n';
        assert(within);
        assert(within.kind ==
               AsyncDeliveryChainRotationKind::WithinEpoch);
        assert(within.published_chain->chain.generation == 6);
        assert(within.published_chain->chain.active_epoch_index == 1);
        assert(within.published_catalog->catalog.generation == 4);
        assert(within.published_catalog->catalog.segments.size() == 2);
        assert(within.successor_path == segment_path(paths, 2));
        assert(sink.segment_catalog_segments() == 2);
        assert(sink.segment_catalog_capacity_remaining() == 0);
        assert(sink.ready());

        assert(sink.live_event(event(102)));
        assert(wait_for([&] { return sink.persisted_records() == 2; }));

        const auto epoch = sink.rotate_chained_segment(
            paths.delivery, paths.catalogs, paths.chain, 2, limits());
        assert(epoch);
        assert(epoch.kind ==
               AsyncDeliveryChainRotationKind::EpochTransition);
        assert(epoch.published_chain->chain.generation == 7);
        assert(epoch.published_chain->chain.active_epoch_index == 2);
        assert(epoch.published_chain->chain.sealed_epochs.size() == 2);
        assert(epoch.published_catalog->catalog.generation == 1);
        assert(epoch.published_catalog->catalog.segments.size() == 1);
        assert(epoch.successor_path == segment_path(paths, 3));
        assert(sink.segment_catalog_segments() == 1);
        assert(sink.segment_catalog_capacity_remaining() == 1);
        assert(sink.rotation_success_count() == 2);
        assert(sink.rotation_failure_count() == 0);
        assert(sink.ready());

        assert(sink.live_event(event(103)));
        assert(wait_for([&] { return sink.persisted_records() == 3; }));
        sink.close();
    }

    const auto selected =
        InterpretationDeliveryCatalogChainAuthority::select_primary(
            paths.delivery, paths.catalogs, paths.chain, limits());
    assert(selected);
    assert(selected.chain_identity->chain.generation == 7);
    assert(selected.chain_identity->chain.active_epoch_index == 2);
    assert(selected.catalog_identities.size() == 3);
    assert(selected.catalog_identities[1].catalog.generation == 5);
    assert(selected.catalog_identities[1].catalog.segments.size() == 2);
    assert(selected.catalog_identities[1].catalog.segments.back().state ==
           DeliverySegmentState::Sealed);
    assert(selected.active_catalog_path == catalog_path(paths, 2, 1));
    assert(selected.active_segment_path == segment_path(paths, 3));
    assert(selected.observed_active->record_count == 1);
    assert(selected.observed_active->last_kinetic_sequence == 103);
    cleanup(paths);
}

}  // namespace

int main() {
#ifndef _WIN32
    test_capacity_routes_within_epoch_then_to_next_epoch();
#endif
    return 0;
}
