#ifdef NDEBUG
#undef NDEBUG
#endif

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#ifndef _WIN32
#include <unistd.h>
#endif

#include "core/AsyncInterpretationDeliveryFileSink.h"
#include "core/InterpretationDeliveryCatalogChainBootstrap.h"
#include "core/InterpretationDeliveryFile.h"
#include "core/InterpretationDeliverySegmentBootstrap.h"

namespace {

using namespace core;
using namespace core::interpretation;
using namespace lob::domain;

struct Paths final {
    std::string delivery;
    std::string catalogs;
    std::string chain;
    std::string legacy;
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
         (std::string("lob_chain_bootstrap_") + label + "_" +
          std::to_string(pid) + "_" + std::to_string(nonce))).string();
    return {root + ".delivery", root + ".catalogs", root + ".chain",
            root + ".legacy"};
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
    for (std::uint64_t epoch = 0; epoch != 3; ++epoch) {
        for (std::uint64_t generation = 1; generation != 6; ++generation) {
            const auto path = catalog_path(paths, epoch, generation);
            std::filesystem::remove(path);
            std::filesystem::remove(path + ".tmp");
            std::filesystem::remove(path + ".bak.1");
        }
    }
    std::filesystem::remove(
        paths.delivery + InterpretationDeliverySegmentRotation::guard_suffix);
    for (const auto& base : {paths.chain, paths.legacy}) {
        std::filesystem::remove(base);
        std::filesystem::remove(base + ".tmp");
        std::filesystem::remove(base + ".bak.1");
        std::filesystem::remove(base + ".bak.2");
    }
}

DeliveryCatalogChainVerificationLimits limits() {
    DeliveryCatalogChainVerificationLimits result;
    result.catalog.delivery.maximum_segments = 3;
    result.catalog.maximum_catalog_bytes =
        InterpretationDeliverySegmentCatalogCodec::header_size +
        3 * InterpretationDeliverySegmentCatalogCodec::descriptor_size +
        InterpretationDeliverySegmentCatalogCodec::footer_size;
    return result;
}

SourceIdentity source() {
    const auto session = SessionId::from_text("CHNBOOT001");
    assert(session);
    return {FeedId{16}, ChannelId{37}, *session, TradingDay{20261008}};
}

InterpretationDeliveryRecord record(std::uint64_t sequence) {
    InterpretationDeliveryRecord value{};
    value.type = DeliveryRecordType::LiveEvent;
    value.event.kinetic_sequence = sequence;
    value.event.record_type = static_cast<std::uint8_t>(
        InterpretationRecordType::Quality);
    value.event.event_type = 0xff;
    value.event.flags = static_cast<std::uint32_t>(
        InterpretationEventFlag::QualityRecord);
    value.event.feed_id = source().feed_id;
    value.event.channel_id = source().channel_id;
    value.event.session_id = source().session_id;
    value.event.trading_day = source().trading_day;
    value.event.validity = value.event.validity_before =
        value.event.validity_after =
            static_cast<std::uint8_t>(StateValidity::Valid);
    return value;
}

class RecordingObserver final : public IPersistenceBoundaryObserver {
public:
    void reached(PersistenceBoundary boundary) noexcept override {
        boundaries.push_back(boundary);
    }

    [[nodiscard]] bool saw(PersistenceBoundary boundary) const {
        return std::find(boundaries.begin(), boundaries.end(), boundary) !=
               boundaries.end();
    }

    std::vector<PersistenceBoundary> boundaries;
};

void test_fresh_initialization_is_idempotent() {
    const auto paths = paths_for("fresh");
    cleanup(paths);
    RecordingObserver observer;
    const auto initialized =
        InterpretationDeliveryCatalogChainBootstrap::initialize(
            paths.delivery, paths.catalogs, paths.chain, {}, 2, limits(),
            &observer);
    assert(initialized);
    assert(initialized.status ==
           DeliveryCatalogChainBootstrapStatus::Initialized);
    assert(initialized.selection->chain_identity->chain.generation == 1);
    assert(initialized.selection->chain_identity->chain.active_epoch_index == 0);
    assert(initialized.selection->catalog_identities.size() == 1);
    assert(initialized.selection->catalog_identities[0].catalog.generation == 1);
    assert(initialized.selection->active_catalog_path ==
           catalog_path(paths, 0, 1));
    assert(initialized.selection->active_segment_path ==
           segment_path(paths, 0));
    assert(!std::filesystem::exists(paths.catalogs));
    assert(observer.saw(
        PersistenceBoundary::DeliveryChainBootstrapCatalogPrepared));
    assert(observer.saw(
        PersistenceBoundary::DeliveryChainBootstrapGraphVerified));
    assert(observer.saw(
        PersistenceBoundary::DeliveryChainBootstrapChainCommitted));
    assert(observer.saw(
        PersistenceBoundary::DeliveryChainBootstrapAuthorityVerified));

    const auto existing =
        InterpretationDeliveryCatalogChainBootstrap::initialize(
            paths.delivery, paths.catalogs, paths.chain, {}, 2, limits());
    assert(existing);
    assert(existing.status ==
           DeliveryCatalogChainBootstrapStatus::ExistingAuthority);
    assert(existing.selection->chain_identity ==
           initialized.selection->chain_identity);
    cleanup(paths);
}

void test_standalone_authority_migrates_copy_on_write() {
    const auto paths = paths_for("migration");
    cleanup(paths);
    const auto legacy = InterpretationDeliverySegmentBootstrap::initialize(
        paths.delivery, paths.legacy, 2, limits().catalog);
    assert(legacy);
    {
        InterpretationDeliveryFileWriter writer(
            legacy.active_path, {}, DeliveryFileSyncMode::Full);
        assert(writer.is_open());
        assert(writer.append(record(100)));
    }
    const auto rotated = InterpretationDeliverySegmentRotation::rotate(
        paths.delivery, paths.legacy, 2, limits().catalog);
    assert(rotated);
    {
        InterpretationDeliveryFileWriter writer(
            rotated.successor_path, {}, DeliveryFileSyncMode::Full);
        assert(writer.is_open());
        assert(writer.append(record(101)));
    }
    const auto legacy_before =
        InterpretationDeliverySegmentCatalogFile::restore_identity(
            paths.legacy, limits().catalog);
    assert(legacy_before);

    const auto migrated =
        InterpretationDeliveryCatalogChainBootstrap::initialize(
            paths.delivery, paths.catalogs, paths.chain, paths.legacy, 2,
            limits());
    assert(migrated);
    assert(migrated.status ==
           DeliveryCatalogChainBootstrapStatus::Migrated);
    assert(migrated.selection->chain_identity->chain.generation == 1);
    assert(migrated.selection->chain_identity->chain.active_segment_count == 2);
    assert(migrated.selection->catalog_identities.front() == legacy_before);
    assert(migrated.selection->observed_active->record_count == 1);
    assert(migrated.selection->observed_active->last_kinetic_sequence == 101);
    assert(InterpretationDeliverySegmentCatalogFile::restore_identity(
               paths.legacy, limits().catalog) == legacy_before);

    AsyncInterpretationDeliveryFileSink::Config config;
    config.path = migrated.selection->active_segment_path;
    config.queue = {8, 8};
    config.file.maximum_transaction_records = 8;
    config.sync_mode = DeliveryFileSyncMode::Full;
    config.initial_segment_catalog_segments = 2;
    config.segment_catalog_capacity = 3;
    AsyncInterpretationDeliveryFileSink sink(config);
    assert(sink.ready());
    const auto chained = sink.rotate_chained_segment(
        paths.delivery, paths.catalogs, paths.chain, 2, limits());
    assert(chained);
    assert(chained.kind == AsyncDeliveryChainRotationKind::WithinEpoch);
    assert(chained.published_chain->chain.generation == 2);
    assert(chained.published_catalog->catalog.segments.size() == 3);
    sink.close();
    cleanup(paths);
}

void test_conflicting_prepared_catalog_fails_closed() {
    const auto paths = paths_for("conflict");
    cleanup(paths);
    {
        InterpretationDeliveryFileWriter writer(
            segment_path(paths, 0), {}, DeliveryFileSyncMode::Full);
        assert(writer.is_open());
    }
    const auto inspected = SegmentedInterpretationDelivery::inspect(
        segment_path(paths, 0), 0, DeliverySegmentState::Active);
    assert(inspected.status == SegmentedDeliveryStatus::Complete);
    assert(inspected.descriptor);
    assert(InterpretationDeliverySegmentCatalogFile::write(
        catalog_path(paths, 0, 1), {2, {*inspected.descriptor}}, 1, nullptr,
        limits().catalog));

    const auto result =
        InterpretationDeliveryCatalogChainBootstrap::initialize(
            paths.delivery, paths.catalogs, paths.chain, {}, 2, limits());
    assert(!result);
    assert(result.status ==
           DeliveryCatalogChainBootstrapStatus::CatalogConflict);
    assert(!std::filesystem::exists(paths.chain));
    cleanup(paths);
}

}  // namespace

int main() {
#ifndef _WIN32
    test_fresh_initialization_is_idempotent();
    test_standalone_authority_migrates_copy_on_write();
    test_conflicting_prepared_catalog_fails_closed();
#endif
    return 0;
}
