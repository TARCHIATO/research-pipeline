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

#include "core/InterpretationDeliveryCatalogChainRotationTransaction.h"
#include "core/InterpretationDeliveryFile.h"
#include "core/InterpretationDeliverySegmentRotation.h"

namespace {

using namespace core;
using namespace core::interpretation;
using namespace lob::domain;

struct Paths final {
    std::string delivery;
    std::string catalogs;
    std::string chain;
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
         (std::string("lob_chain_rotation_transaction_") + label + "_" +
          std::to_string(pid) + "_" + std::to_string(nonce))).string();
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
    for (std::uint64_t index = 0; index != 4; ++index)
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
    const auto session = SessionId::from_text("DLVCHAIN03");
    assert(session);
    return {FeedId{12}, ChannelId{19}, *session, TradingDay{20261006}};
}

InterpretationDeliveryRecord live(std::uint64_t sequence) {
    InterpretationDeliveryRecord record{};
    record.type = DeliveryRecordType::LiveEvent;
    record.event.kinetic_sequence = sequence;
    record.event.record_type = static_cast<std::uint8_t>(
        InterpretationRecordType::Quality);
    record.event.event_type = 0xff;
    record.event.flags = static_cast<std::uint32_t>(
        InterpretationEventFlag::QualityRecord);
    record.event.feed_id = source().feed_id;
    record.event.channel_id = source().channel_id;
    record.event.session_id = source().session_id;
    record.event.trading_day = source().trading_day;
    record.event.validity = record.event.validity_before =
        record.event.validity_after =
            static_cast<std::uint8_t>(StateValidity::Valid);
    return record;
}

DeliverySegmentDescriptor create_segment(
    const Paths& paths, std::uint64_t index, std::uint64_t sequence,
    DeliverySegmentState state,
    const lob::utils::Sha256::Digest& previous = {}) {
    {
        InterpretationDeliveryFileWriter writer(
            segment_path(paths, index), {}, DeliveryFileSyncMode::Full);
        assert(writer.is_open() && writer.append(live(sequence)));
    }
    const auto inspected = SegmentedInterpretationDelivery::inspect(
        segment_path(paths, index), index, state, previous);
    assert(inspected.status == SegmentedDeliveryStatus::Complete);
    assert(inspected.descriptor);
    return *inspected.descriptor;
}

DeliverySegmentCatalogIdentity publish(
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
    const auto historical = publish(
        catalog_path(paths, 0, 2), {2, {historical_segment}});
    const auto active = publish(
        catalog_path(paths, 1, 3), {3, {active_segment}});
    const DeliveryCatalogChain chain{
        5,
        {{0, 0, 1, 2, historical.artifact_digest, {}}},
        1, 1, 1, 3, active.artifact_digest, historical.artifact_digest};
    assert(InterpretationDeliveryCatalogChainFile::write(
        paths.chain, chain, 2, nullptr, limits().chain));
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

void test_transaction_publishes_chain_last() {
    const auto paths = paths_for("success");
    seed(paths);
    RecordingObserver observer;
    const auto result =
        InterpretationDeliveryCatalogChainRotationTransaction::execute(
            paths.delivery, paths.catalogs, paths.chain, 2, limits(),
            &observer);
    assert(result);
    assert(result.previous_chain->chain.generation == 5);
    assert(result.published_chain->chain.generation == 6);
    assert(result.published_chain->chain.active_epoch_index == 1);
    assert(result.published_chain->chain.active_segment_count == 2);
    assert(result.published_catalog->catalog.generation == 4);
    assert(result.published_catalog->catalog.segments.size() == 2);
    assert(result.published_catalog_path == catalog_path(paths, 1, 4));
    assert(result.successor_segment_path == segment_path(paths, 2));
    assert(std::filesystem::file_size(result.successor_segment_path) == 0);
    assert(InterpretationDeliverySegmentCatalogFile::restore_identity(
        catalog_path(paths, 1, 3), limits().catalog));
    assert(observer.saw(
        PersistenceBoundary::DeliveryChainRotationSuccessorPrepared));
    assert(observer.saw(
        PersistenceBoundary::DeliveryChainRotationCatalogPrepared));
    assert(observer.saw(
        PersistenceBoundary::DeliveryChainRotationGraphVerified));
    assert(observer.saw(
        PersistenceBoundary::DeliveryChainRotationChainCommitted));
    assert(observer.saw(
        PersistenceBoundary::DeliveryChainRotationAuthorityVerified));
    const auto selected =
        InterpretationDeliveryCatalogChainAuthority::select_primary(
            paths.delivery, paths.catalogs, paths.chain, limits());
    assert(selected);
    assert(selected.chain_identity == result.published_chain);
    assert(selected.active_catalog_path == catalog_path(paths, 1, 4));
    assert(selected.active_segment_path == segment_path(paths, 2));
    cleanup(paths);
}

void test_capacity_routes_away_before_mutation() {
    const auto paths = paths_for("capacity");
    seed(paths);
    auto one = limits();
    one.catalog.delivery.maximum_segments = 1;
    one.catalog.maximum_catalog_bytes =
        InterpretationDeliverySegmentCatalogCodec::header_size +
        InterpretationDeliverySegmentCatalogCodec::descriptor_size +
        InterpretationDeliverySegmentCatalogCodec::footer_size;
    const auto before =
        InterpretationDeliveryCatalogChainFile::restore_identity(
            paths.chain, one.chain);
    const auto result =
        InterpretationDeliveryCatalogChainRotationTransaction::execute(
            paths.delivery, paths.catalogs, paths.chain, 2, one);
    assert(!result && result.status ==
        DeliveryCatalogChainRotationTransactionStatus::PlanRejected);
    assert(result.plan_status ==
        DeliveryCatalogChainRotationStatus::ActiveCatalogAtCapacity);
    assert(InterpretationDeliveryCatalogChainFile::restore_identity(
               paths.chain, one.chain) == before);
    assert(!std::filesystem::exists(segment_path(paths, 2)));
    cleanup(paths);
}

}  // namespace

int main() {
#ifndef _WIN32
    test_transaction_publishes_chain_last();
    test_capacity_routes_away_before_mutation();
#endif
    return 0;
}
