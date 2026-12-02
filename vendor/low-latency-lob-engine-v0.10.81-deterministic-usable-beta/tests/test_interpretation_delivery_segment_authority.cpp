#ifdef NDEBUG
#undef NDEBUG
#endif

#include <cassert>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

#ifndef _WIN32
#include <unistd.h>
#endif

#include "core/InterpretationDeliveryFile.h"
#include "core/InterpretationDeliverySegmentAuthority.h"
#include "core/InterpretationDeliverySegmentRotation.h"

namespace {

using namespace core::interpretation;
using namespace lob::domain;

struct Paths final {
    std::string base;
    std::string catalog;
};

Paths paths_for(const char* suffix) {
#ifndef _WIN32
    const auto pid = static_cast<unsigned long long>(::getpid());
#else
    const auto pid = 0ULL;
#endif
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    const auto base =
        (std::filesystem::temp_directory_path() /
         (std::string("lob_delivery_authority_") + suffix + "_" +
          std::to_string(pid) + "_" + std::to_string(nonce))).string();
    return {base, base + ".catalog"};
}

SourceIdentity source() {
    const auto session = SessionId::from_text("DLVAUTH001");
    assert(session);
    return {FeedId{10}, ChannelId{19}, *session, TradingDay{20261004}};
}

InterpretationDeliveryRecord snapshot_begin() {
    InterpretationDeliveryRecord record{};
    record.type = DeliveryRecordType::SnapshotBegin;
    record.transaction_id = 41;
    record.snapshot_header.source = source();
    record.snapshot_header.last_kinetic_sequence = 5;
    record.snapshot_header.validity = StateValidity::Valid;
    return record;
}

InterpretationDeliveryRecord snapshot_commit() {
    InterpretationDeliveryRecord record{};
    record.type = DeliveryRecordType::SnapshotCommit;
    record.transaction_id = 41;
    return record;
}

InterpretationDeliveryRecord live(std::uint64_t sequence) {
    InterpretationDeliveryRecord record{};
    record.type = DeliveryRecordType::LiveEvent;
    record.event.kinetic_sequence = sequence;
    record.event.record_type = static_cast<std::uint8_t>(
        core::InterpretationRecordType::Quality);
    record.event.event_type = 0xff;
    record.event.flags = static_cast<std::uint32_t>(
        core::InterpretationEventFlag::QualityRecord);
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

void remove_artifacts(const Paths& paths) {
    for (std::uint64_t index = 0; index != 3; ++index)
        std::filesystem::remove(segment_path(paths.base, index));
    std::filesystem::remove(
        paths.base + InterpretationDeliverySegmentRotation::guard_suffix);
    std::filesystem::remove(paths.catalog);
    std::filesystem::remove(paths.catalog + ".tmp");
    std::filesystem::remove(paths.catalog + ".bak.1");
    std::filesystem::remove(paths.catalog + ".bak.2");
}

DeliverySegmentCatalog seed(const Paths& paths) {
    remove_artifacts(paths);
    {
        InterpretationDeliveryFileWriter writer(
            segment_path(paths.base, 0), {}, DeliveryFileSyncMode::Full);
        assert(writer.is_open());
        assert(writer.append(snapshot_begin()));
        assert(writer.append(snapshot_commit()));
        assert(writer.append(live(6)));
    }
    const auto inspected = SegmentedInterpretationDelivery::inspect(
        segment_path(paths.base, 0), 0, DeliverySegmentState::Active);
    assert(inspected.status == SegmentedDeliveryStatus::Complete);
    assert(inspected.descriptor);
    DeliverySegmentCatalog catalog{1, {*inspected.descriptor}};
    assert(InterpretationDeliverySegmentCatalogFile::write(
        paths.catalog, catalog, 2));
    return catalog;
}

void test_selects_exact_primary_and_observes_active_growth() {
    const auto paths = paths_for("growth");
    const auto published = seed(paths);
    {
        InterpretationDeliveryFileWriter writer(
            segment_path(paths.base, 0), {}, DeliveryFileSyncMode::Full);
        assert(writer.is_open());
        assert(writer.append(live(7)));
    }
    const auto selected =
        InterpretationDeliverySegmentAuthority::select_primary(
            paths.base, paths.catalog);
    assert(selected);
    assert(selected.catalog_identity->catalog == published);
    assert(selected.active_path == segment_path(paths.base, 0));
    assert(selected.observed_active->record_count == 4);
    assert(selected.observed_active->last_kinetic_sequence == 7);
    assert(selected.observed_active->committed_bytes >
           published.segments[0].committed_bytes);
    remove_artifacts(paths);
}

void test_rotation_authority_selects_empty_successor() {
    const auto paths = paths_for("rotated");
    (void)seed(paths);
    const auto rotated = InterpretationDeliverySegmentRotation::rotate(
        paths.base, paths.catalog);
    assert(rotated);
    const auto selected =
        InterpretationDeliverySegmentAuthority::select_primary(
            paths.base, paths.catalog);
    assert(selected);
    assert(selected.catalog_identity->catalog.generation == 2);
    assert(selected.active_path == segment_path(paths.base, 1));
    assert(selected.observed_active->record_count == 0);
    assert(selected.catalog_identity->catalog.segments[0].state ==
           DeliverySegmentState::Sealed);

    std::filesystem::remove(segment_path(paths.base, 0));
    const auto missing =
        InterpretationDeliverySegmentAuthority::select_primary(
            paths.base, paths.catalog);
    assert(!missing);
    assert(missing.status == DeliverySegmentAuthorityStatus::TopologyMismatch);
    remove_artifacts(paths);
}

void test_mutation_and_live_writer_fail_closed() {
    const auto paths = paths_for("faults");
    (void)seed(paths);
    {
        InterpretationDeliveryFileWriter writer(
            segment_path(paths.base, 0), {}, DeliveryFileSyncMode::None);
        assert(writer.is_open());
        const auto busy =
            InterpretationDeliverySegmentAuthority::select_primary(
                paths.base, paths.catalog);
        assert(!busy);
        assert(busy.status ==
               DeliverySegmentAuthorityStatus::TopologyMismatch);
    }
    {
        std::fstream file(segment_path(paths.base, 0),
                          std::ios::binary | std::ios::in | std::ios::out);
        assert(file);
        const auto byte = file.get();
        assert(byte != std::char_traits<char>::eof());
        file.seekp(0);
        file.put(static_cast<char>(byte ^ 1));
        assert(file);
    }
    const auto corrupted =
        InterpretationDeliverySegmentAuthority::select_primary(
            paths.base, paths.catalog);
    assert(!corrupted);
    assert(corrupted.status ==
           DeliverySegmentAuthorityStatus::TopologyMismatch);
    remove_artifacts(paths);
}

void test_configuration_and_catalog_restore_failures() {
    const auto paths = paths_for("invalid");
    remove_artifacts(paths);
    assert(InterpretationDeliverySegmentAuthority::select_primary(
               paths.base, paths.catalog).status ==
           DeliverySegmentAuthorityStatus::CatalogRestoreFailed);
    assert(InterpretationDeliverySegmentAuthority::select_primary(
               paths.base, paths.base).status ==
           DeliverySegmentAuthorityStatus::InvalidConfiguration);
    assert(InterpretationDeliverySegmentAuthority::select_primary(
               "", paths.catalog).status ==
           DeliverySegmentAuthorityStatus::InvalidConfiguration);
    remove_artifacts(paths);
}

}  // namespace

int main() {
    test_selects_exact_primary_and_observes_active_growth();
    test_rotation_authority_selects_empty_successor();
    test_mutation_and_live_writer_fail_closed();
    test_configuration_and_catalog_restore_failures();
    return 0;
}
