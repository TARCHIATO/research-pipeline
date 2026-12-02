#ifdef NDEBUG
#undef NDEBUG
#endif

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "core/InterpretationDeliveryFile.h"
#include "core/InterpretationDeliverySegmentRotation.h"

namespace {

using namespace core;
using namespace core::interpretation;
using namespace lob::domain;

std::filesystem::path unique_path(const char* label) {
#ifndef _WIN32
    const auto pid = static_cast<unsigned long long>(::getpid());
#else
    const auto pid = 0ULL;
#endif
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    return std::filesystem::temp_directory_path() /
        (std::string("lob_delivery_rotation_") + label + "_" +
         std::to_string(pid) + "_" + std::to_string(nonce));
}

SourceIdentity source() {
    const auto session = SessionId::from_text("DLVROT0001");
    assert(session);
    return {FeedId{8}, ChannelId{15}, *session, TradingDay{20261004}};
}

InterpretationDeliveryRecord snapshot_begin(
    std::uint64_t transaction, std::uint64_t sequence) {
    InterpretationDeliveryRecord record{};
    record.type = DeliveryRecordType::SnapshotBegin;
    record.transaction_id = transaction;
    record.snapshot_header.source = source();
    record.snapshot_header.last_kinetic_sequence = sequence;
    record.snapshot_header.validity = StateValidity::Valid;
    return record;
}

InterpretationDeliveryRecord snapshot_commit(std::uint64_t transaction) {
    InterpretationDeliveryRecord record{};
    record.type = DeliveryRecordType::SnapshotCommit;
    record.transaction_id = transaction;
    return record;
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

std::string segment_path(const std::string& base, std::uint64_t index) {
    const auto path =
        SegmentedInterpretationDelivery::segment_path(base, index);
    assert(path);
    return *path;
}

void remove_artifacts(const std::string& base, const std::string& catalog) {
    for (std::uint64_t index = 0; index != 4; ++index)
        std::filesystem::remove(segment_path(base, index));
    std::filesystem::remove(
        base + InterpretationDeliverySegmentRotation::guard_suffix);
    std::filesystem::remove(catalog);
    std::filesystem::remove(catalog + ".tmp");
    for (std::size_t index = 1; index <= 3; ++index)
        std::filesystem::remove(
            catalog + ".bak." + std::to_string(index));
}

DeliverySegmentCatalog seed_authority(
    const std::string& base, const std::string& catalog,
    std::uint64_t generation = 1) {
    remove_artifacts(base, catalog);
    {
        InterpretationDeliveryFileWriter writer(
            segment_path(base, 0), {}, DeliveryFileSyncMode::Full);
        assert(writer.is_open());
        assert(writer.append(snapshot_begin(11, 5)));
        assert(writer.append(snapshot_commit(11)));
        assert(writer.append(live(6)));
    }
    const auto inspection = SegmentedInterpretationDelivery::inspect(
        segment_path(base, 0), 0, DeliverySegmentState::Active);
    assert(inspection.status == SegmentedDeliveryStatus::Complete);
    assert(inspection.descriptor);
    DeliverySegmentCatalog authority{generation, {*inspection.descriptor}};
    assert(InterpretationDeliverySegmentCatalogFile::write(
        catalog, authority, 2));
    return authority;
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

void test_rotation_publishes_exact_new_authority() {
    const auto base = unique_path("success").string();
    const auto catalog = base + ".catalog";
    const auto previous = seed_authority(base, catalog);
    RecordingObserver observer;

    const auto result = InterpretationDeliverySegmentRotation::rotate(
        base, catalog, 2, {}, &observer);
    assert(result);
    assert(result.status == DeliverySegmentRotationStatus::Rotated);
    assert(result.previous_catalog);
    assert(result.previous_catalog->catalog == previous);
    assert(result.published_catalog);
    assert(result.published_catalog->catalog.generation == 2);
    assert(result.published_catalog->catalog.segments.size() == 2);
    const auto& sealed = result.published_catalog->catalog.segments[0];
    const auto& active = result.published_catalog->catalog.segments[1];
    assert(sealed.state == DeliverySegmentState::Sealed);
    const DeliverySegmentDescriptor expected_sealed{
        previous.segments[0].segment_index,
        DeliverySegmentState::Sealed,
        previous.segments[0].committed_bytes,
        previous.segments[0].record_count,
        previous.segments[0].transaction_count,
        previous.segments[0].first_source,
        previous.segments[0].last_source,
        previous.segments[0].first_kinetic_sequence,
        previous.segments[0].last_kinetic_sequence,
        previous.segments[0].starts_with_snapshot,
        previous.segments[0].content_digest,
        previous.segments[0].previous_segment_digest};
    assert(sealed == expected_sealed);
    assert(active.segment_index == 1);
    assert(active.state == DeliverySegmentState::Active);
    assert(active.record_count == 0);
    assert(active.committed_bytes == 0);
    assert(active.previous_segment_digest == sealed.content_digest);
    assert(result.successor_path == segment_path(base, 1));
    assert(std::filesystem::file_size(result.successor_path) == 0);

#ifndef _WIN32
    struct stat metadata {};
    assert(::stat(result.successor_path.c_str(), &metadata) == 0);
    assert((metadata.st_mode & 0777) == 0600);
#endif

    const auto restored =
        InterpretationDeliverySegmentCatalogFile::restore_identity(catalog);
    assert(restored == result.published_catalog);
    const auto verified = SegmentedInterpretationDelivery::verify(
        base, restored->catalog);
    assert(verified.status == SegmentedDeliveryStatus::Complete);
    assert(verified.segments_verified == 2);
    assert(verified.total_records == 3);
    assert(verified.total_transactions == 1);
    assert(verified.last_kinetic_sequence == 6);
    assert(observer.saw(PersistenceBoundary::DeliverySuccessorCreated));
    assert(observer.saw(PersistenceBoundary::DeliverySuccessorSynced));
    assert(observer.saw(PersistenceBoundary::DeliverySuccessorClosed));
    assert(observer.saw(
        PersistenceBoundary::DeliverySuccessorDirectorySynced));
    assert(observer.saw(
        PersistenceBoundary::DeliveryRotationCatalogPublished));
    assert(observer.saw(PersistenceBoundary::DeliveryRotationVerified));

    const auto empty_rotation =
        InterpretationDeliverySegmentRotation::rotate(base, catalog);
    assert(!empty_rotation);
    assert(empty_rotation.status ==
           DeliverySegmentRotationStatus::ActiveSegmentEmpty);
    remove_artifacts(base, catalog);
}

void test_rotation_accepts_only_an_unchanged_published_prefix() {
    const auto base = unique_path("prefix").string();
    const auto catalog = base + ".catalog";
    (void)seed_authority(base, catalog);
    const auto first =
        InterpretationDeliverySegmentRotation::rotate(base, catalog);
    assert(first);
    {
        InterpretationDeliveryFileWriter writer(
            segment_path(base, 1), {}, DeliveryFileSyncMode::Full);
        assert(writer.is_open());
        assert(writer.append(live(7)));
        assert(writer.append(live(8)));
    }
    const auto second =
        InterpretationDeliverySegmentRotation::rotate(base, catalog);
    assert(second);
    assert(second.published_catalog->catalog.generation == 3);
    assert(second.published_catalog->catalog.segments.size() == 3);
    const auto& sealed = second.published_catalog->catalog.segments[1];
    assert(sealed.state == DeliverySegmentState::Sealed);
    assert(sealed.record_count == 2);
    assert(sealed.first_kinetic_sequence == 7);
    assert(sealed.last_kinetic_sequence == 8);
    assert(second.published_catalog->catalog.segments[2].state ==
           DeliverySegmentState::Active);
    assert(SegmentedInterpretationDelivery::verify(
               base, second.published_catalog->catalog).status ==
           SegmentedDeliveryStatus::Complete);

    const auto original = segment_path(base, 1);
    {
        std::fstream file(original,
                          std::ios::binary | std::ios::in | std::ios::out);
        assert(file);
        file.seekg(0);
        const auto byte = file.get();
        assert(byte != std::char_traits<char>::eof());
        file.seekp(0);
        file.put(static_cast<char>(byte ^ 1));
        assert(file);
    }
    assert(InterpretationDeliverySegmentRotation::rotate(
               base, catalog).status ==
           DeliverySegmentRotationStatus::TopologyMismatch);
    remove_artifacts(base, catalog);
}

void test_existing_empty_successor_is_retry_safe() {
    const auto base = unique_path("retry").string();
    const auto catalog = base + ".catalog";
    (void)seed_authority(base, catalog);
    {
        std::ofstream orphan(segment_path(base, 1),
                             std::ios::binary | std::ios::trunc);
        assert(orphan);
    }
#ifndef _WIN32
    assert(::chmod(segment_path(base, 1).c_str(), 0644) == 0);
#endif
    const auto result =
        InterpretationDeliverySegmentRotation::rotate(base, catalog);
    assert(result);
#ifndef _WIN32
    struct stat metadata {};
    assert(::stat(segment_path(base, 1).c_str(), &metadata) == 0);
    assert((metadata.st_mode & 0777) == 0600);
#endif
    remove_artifacts(base, catalog);
}

void test_invalid_inputs_limits_and_generation() {
    const auto base = unique_path("invalid").string();
    const auto catalog = base + ".catalog";
    assert(InterpretationDeliverySegmentRotation::rotate(base, catalog).status ==
           DeliverySegmentRotationStatus::CatalogRestoreFailed);
    assert(InterpretationDeliverySegmentRotation::rotate(base, base).status ==
           DeliverySegmentRotationStatus::InvalidConfiguration);
    assert(InterpretationDeliverySegmentRotation::rotate(
               base, catalog, 1).status ==
           DeliverySegmentRotationStatus::InvalidConfiguration);

    auto authority = seed_authority(
        base, catalog, std::numeric_limits<std::uint64_t>::max());
    assert(InterpretationDeliverySegmentRotation::rotate(base, catalog).status ==
           DeliverySegmentRotationStatus::GenerationExhausted);

    authority.generation = 2;
    assert(InterpretationDeliverySegmentCatalogFile::write(
        catalog, authority, 2));
    DeliverySegmentCatalogCodecLimits limits;
    limits.delivery.maximum_segments = 1;
    assert(InterpretationDeliverySegmentRotation::rotate(
               base, catalog, 2, limits).status ==
           DeliverySegmentRotationStatus::LimitExceeded);
    remove_artifacts(base, catalog);
}

void test_busy_or_invalid_storage_fails_closed() {
    const auto base = unique_path("busy").string();
    const auto catalog = base + ".catalog";
    (void)seed_authority(base, catalog);

#ifndef _WIN32
    const auto guard_path =
        base + InterpretationDeliverySegmentRotation::guard_suffix;
    const int guard = ::open(
        guard_path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    assert(guard >= 0);
    assert(::flock(guard, LOCK_EX | LOCK_NB) == 0);
    assert(InterpretationDeliverySegmentRotation::rotate(base, catalog).status ==
           DeliverySegmentRotationStatus::OwnershipUnavailable);
    assert(::flock(guard, LOCK_UN) == 0);
    assert(::close(guard) == 0);
#endif

    {
        InterpretationDeliveryFileWriter writer(
            segment_path(base, 0), {}, DeliveryFileSyncMode::None);
        assert(writer.is_open());
        assert(InterpretationDeliverySegmentRotation::rotate(
                   base, catalog).status ==
               DeliverySegmentRotationStatus::TopologyMismatch);
    }

    {
        std::ofstream orphan(segment_path(base, 1),
                             std::ios::binary | std::ios::trunc);
        assert(orphan);
        orphan << "not empty";
    }
    assert(InterpretationDeliverySegmentRotation::rotate(base, catalog).status ==
           DeliverySegmentRotationStatus::SuccessorUnavailable);
    assert(InterpretationDeliverySegmentCatalogFile::restore(catalog)->generation ==
           1);
    remove_artifacts(base, catalog);
}

}  // namespace

int main() {
    test_rotation_publishes_exact_new_authority();
    test_rotation_accepts_only_an_unchanged_published_prefix();
    test_existing_empty_successor_is_retry_safe();
    test_invalid_inputs_limits_and_generation();
    test_busy_or_invalid_storage_fails_closed();
    return 0;
}
