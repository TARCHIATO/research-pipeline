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
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

#include "core/InterpretationDeliveryCatalogEpochTransaction.h"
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
         (std::string("lob_epoch_transaction_") + label + "_" +
          std::to_string(pid) + "_" + std::to_string(nonce))).string();
    return {root + ".delivery", root + ".catalog", root + ".chain"};
}

std::string segment_path(const Paths& paths, std::uint64_t index) {
    const auto path = SegmentedInterpretationDelivery::segment_path(
        paths.delivery, index);
    assert(path);
    return *path;
}

std::string catalog_path(
    const Paths& paths, std::uint64_t epoch,
    std::uint64_t generation) {
    const auto path =
        InterpretationDeliveryCatalogChainAuthority::catalog_artifact_path(
            paths.catalogs, epoch, generation);
    assert(path);
    return *path;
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

SourceIdentity source() {
    const auto session = SessionId::from_text("DLVEPOCH02");
    assert(session);
    return {FeedId{11}, ChannelId{16}, *session, TradingDay{20261006}};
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

DeliveryCatalogChainVerificationLimits limits() {
    DeliveryCatalogChainVerificationLimits result;
    result.catalog.delivery.maximum_segments = 2;
    result.catalog.maximum_catalog_bytes =
        InterpretationDeliverySegmentCatalogCodec::header_size +
        2 * InterpretationDeliverySegmentCatalogCodec::descriptor_size +
        InterpretationDeliverySegmentCatalogCodec::footer_size;
    return result;
}

DeliverySegmentDescriptor append_and_inspect(
    const Paths& paths, std::uint64_t index, std::uint64_t sequence,
    DeliverySegmentState state,
    const lob::utils::Sha256::Digest& previous = {}) {
    {
        InterpretationDeliveryFileWriter writer(
            segment_path(paths, index), {}, DeliveryFileSyncMode::Full);
        assert(writer.is_open());
        assert(writer.append(live(sequence)));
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
    const auto identity =
        InterpretationDeliverySegmentCatalogFile::restore_identity(
            path, limits().catalog);
    assert(identity);
    return *identity;
}

void seed(const Paths& paths) {
    cleanup(paths);
    const auto first = append_and_inspect(
        paths, 0, 100, DeliverySegmentState::Sealed);
    const auto second = append_and_inspect(
        paths, 1, 101, DeliverySegmentState::Sealed,
        first.content_digest);
    const auto active = append_and_inspect(
        paths, 2, 102, DeliverySegmentState::Active,
        second.content_digest);
    const auto historical = publish_catalog(
        catalog_path(paths, 0, 2), {2, {first}});
    const auto current = publish_catalog(
        catalog_path(paths, 1, 3), {3, {second, active}});
    const DeliveryCatalogChain chain{
        5,
        {{0, 0, 1, 2, historical.artifact_digest, {}}},
        1,
        1,
        2,
        3,
        current.artifact_digest,
        historical.artifact_digest,
    };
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

void test_transaction_commits_chain_last() {
    const auto paths = paths_for("success");
    seed(paths);
    const auto old_chain =
        InterpretationDeliveryCatalogChainFile::restore_identity(
            paths.chain, limits().chain);
    assert(old_chain);
    RecordingObserver observer;
    const auto result =
        InterpretationDeliveryCatalogEpochTransaction::execute(
            paths.delivery, paths.catalogs, paths.chain, 2, limits(),
            &observer);
    assert(result);
    assert(result.previous_chain == old_chain);
    assert(result.published_chain->chain.generation == 6);
    assert(result.published_chain->chain.sealed_epochs.size() == 2);
    assert(result.published_chain->chain.active_epoch_index == 2);
    assert(result.sealed_catalog->catalog.generation == 4);
    assert(result.next_active_catalog->catalog.generation == 1);
    assert(result.next_active_catalog->catalog.segments.front().segment_index ==
           3);
    assert(result.sealed_catalog_path == catalog_path(paths, 1, 4));
    assert(result.next_active_catalog_path == catalog_path(paths, 2, 1));
    assert(result.successor_segment_path == segment_path(paths, 3));
    assert(std::filesystem::file_size(result.successor_segment_path) == 0);
    assert(InterpretationDeliverySegmentCatalogFile::restore_identity(
               catalog_path(paths, 1, 3), limits().catalog));
    assert(observer.saw(
        PersistenceBoundary::DeliveryEpochSuccessorPrepared));
    assert(observer.saw(
        PersistenceBoundary::DeliveryEpochSealedCatalogPrepared));
    assert(observer.saw(
        PersistenceBoundary::DeliveryEpochNextCatalogPrepared));
    assert(observer.saw(
        PersistenceBoundary::DeliveryEpochPreparedGraphVerified));
    assert(observer.saw(PersistenceBoundary::DeliveryEpochChainCommitted));
    assert(observer.saw(
        PersistenceBoundary::DeliveryEpochAuthorityVerified));
    const auto selected =
        InterpretationDeliveryCatalogChainAuthority::select_primary(
            paths.delivery, paths.catalogs, paths.chain, limits());
    assert(selected);
    assert(selected.chain_identity == result.published_chain);
    assert(selected.active_catalog_path == catalog_path(paths, 2, 1));
    assert(selected.active_segment_path == segment_path(paths, 3));
    cleanup(paths);
}

void test_conflict_preserves_old_authority() {
    const auto paths = paths_for("conflict");
    seed(paths);
    const auto before =
        InterpretationDeliveryCatalogChainFile::restore_identity(
            paths.chain, limits().chain);
    assert(before);
    auto conflicting =
        InterpretationDeliverySegmentCatalogFile::restore(
            catalog_path(paths, 1, 3), limits().catalog);
    assert(conflicting);
    conflicting->generation = 4;
    (void)publish_catalog(
        catalog_path(paths, 1, 4), std::move(*conflicting));
    const auto result =
        InterpretationDeliveryCatalogEpochTransaction::execute(
            paths.delivery, paths.catalogs, paths.chain, 2, limits());
    assert(!result && result.status ==
        DeliveryCatalogEpochTransactionStatus::CatalogConflict);
    const auto after =
        InterpretationDeliveryCatalogChainFile::restore_identity(
            paths.chain, limits().chain);
    assert(after == before);
    cleanup(paths);
}

#ifndef _WIN32
void test_exclusive_ownership_and_plan_rejection() {
    const auto paths = paths_for("ownership");
    seed(paths);
    const auto guard =
        paths.delivery + InterpretationDeliverySegmentRotation::guard_suffix;
    const int fd = ::open(guard.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    assert(fd >= 0);
    assert(::flock(fd, LOCK_EX | LOCK_NB) == 0);
    auto result = InterpretationDeliveryCatalogEpochTransaction::execute(
        paths.delivery, paths.catalogs, paths.chain, 2, limits());
    assert(!result && result.status ==
        DeliveryCatalogEpochTransactionStatus::OwnershipUnavailable);
    assert(::flock(fd, LOCK_UN) == 0);
    assert(::close(fd) == 0);

    auto roomy = limits();
    roomy.catalog.delivery.maximum_segments = 3;
    roomy.catalog.maximum_catalog_bytes +=
        InterpretationDeliverySegmentCatalogCodec::descriptor_size;
    result = InterpretationDeliveryCatalogEpochTransaction::execute(
        paths.delivery, paths.catalogs, paths.chain, 2, roomy);
    assert(!result && result.status ==
        DeliveryCatalogEpochTransactionStatus::PlanRejected);
    assert(result.plan_status ==
        DeliveryCatalogEpochTransitionStatus::ActiveCatalogNotAtCapacity);
    cleanup(paths);
}
#endif

}  // namespace

int main() {
#ifndef _WIN32
    test_transaction_commits_chain_last();
    test_conflict_preserves_old_authority();
    test_exclusive_ownership_and_plan_rejection();
#endif
    return 0;
}
