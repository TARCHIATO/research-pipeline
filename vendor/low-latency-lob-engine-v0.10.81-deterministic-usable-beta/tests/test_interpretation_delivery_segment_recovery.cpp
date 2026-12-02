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

#include "core/InterpretationDeliverySegmentBootstrap.h"
#include "core/InterpretationDeliverySegmentRecovery.h"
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
         (std::string("lob_delivery_recovery_") + suffix + "_" +
          std::to_string(pid) + "_" + std::to_string(nonce))).string();
    return {base, base + ".catalog"};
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

SourceIdentity source() {
    const auto session = SessionId::from_text("DLVRECOV01");
    assert(session);
    return {FeedId{15}, ChannelId{30}, *session, TradingDay{20261005}};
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

InterpretationDeliveryRecord snapshot_begin(std::uint64_t sequence) {
    InterpretationDeliveryRecord record{};
    record.type = DeliveryRecordType::SnapshotBegin;
    record.transaction_id = 71;
    record.snapshot_header.source = source();
    record.snapshot_header.last_kinetic_sequence = sequence;
    record.snapshot_header.validity = StateValidity::Valid;
    return record;
}

void bootstrap(const Paths& paths) {
    remove_artifacts(paths);
    const auto result = InterpretationDeliverySegmentBootstrap::initialize(
        paths.base, paths.catalog);
    assert(result);
}

void test_selects_complete_active_without_mutation() {
    const auto paths = paths_for("complete");
    bootstrap(paths);
    {
        InterpretationDeliveryFileWriter writer(
            segment_path(paths.base, 0), {}, DeliveryFileSyncMode::Full);
        assert(writer.is_open());
        assert(writer.append(live(1)));
    }
    const auto before = std::filesystem::file_size(segment_path(paths.base, 0));
    const auto result = InterpretationDeliverySegmentRecovery::recover_primary(
        paths.base, paths.catalog);
    assert(result && !result.repaired());
    assert(result.status == DeliverySegmentRecoveryStatus::Selected);
    assert(result.selection->observed_active->record_count == 1);
    assert(std::filesystem::file_size(segment_path(paths.base, 0)) == before);
    remove_artifacts(paths);
}

void test_repairs_only_incomplete_active_tail() {
    const auto paths = paths_for("tail");
    bootstrap(paths);
    {
        InterpretationDeliveryFileWriter writer(
            segment_path(paths.base, 0), {}, DeliveryFileSyncMode::Full);
        assert(writer.is_open());
        assert(writer.append(live(1)));
        assert(writer.append(snapshot_begin(1)));
    }
    const auto incomplete = InterpretationDeliveryFileScanner::scan(
        segment_path(paths.base, 0));
    assert(incomplete.status ==
           DeliveryFileScanStatus::IncompleteTransaction);
    assert(incomplete.record_count == 1);
    const auto result = InterpretationDeliverySegmentRecovery::recover_primary(
        paths.base, paths.catalog);
    assert(result && result.repaired());
    assert(result.selection->observed_active->record_count == 1);
    assert(result.selection->observed_active->last_kinetic_sequence == 1);
    const auto complete = InterpretationDeliveryFileScanner::scan(
        segment_path(paths.base, 0));
    assert(complete.status == DeliveryFileScanStatus::Complete);
    assert(complete.record_count == 1);
    remove_artifacts(paths);
}

void test_missing_active_is_never_recreated() {
    const auto paths = paths_for("missing");
    bootstrap(paths);
    std::filesystem::remove(segment_path(paths.base, 0));
    const auto result = InterpretationDeliverySegmentRecovery::recover_primary(
        paths.base, paths.catalog);
    assert(!result);
    assert(result.status ==
           DeliverySegmentRecoveryStatus::ActiveRecoveryFailed);
    assert(!std::filesystem::exists(segment_path(paths.base, 0)));
    remove_artifacts(paths);
}

void test_sealed_corruption_and_writer_contention_fail_closed() {
    {
        const auto paths = paths_for("sealed");
        bootstrap(paths);
        {
            InterpretationDeliveryFileWriter writer(
                segment_path(paths.base, 0), {}, DeliveryFileSyncMode::Full);
            assert(writer.is_open());
            assert(writer.append(live(1)));
        }
        assert(InterpretationDeliverySegmentRotation::rotate(
            paths.base, paths.catalog));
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
        const auto result =
            InterpretationDeliverySegmentRecovery::recover_primary(
                paths.base, paths.catalog);
        assert(!result);
        assert(result.status ==
               DeliverySegmentRecoveryStatus::SealedTopologyMismatch);
        remove_artifacts(paths);
    }
    {
        const auto paths = paths_for("busy");
        bootstrap(paths);
        InterpretationDeliveryFileWriter writer(
            segment_path(paths.base, 0), {}, DeliveryFileSyncMode::Full);
        assert(writer.is_open());
        const auto result =
            InterpretationDeliverySegmentRecovery::recover_primary(
                paths.base, paths.catalog);
        assert(!result);
        assert(result.status ==
               DeliverySegmentRecoveryStatus::ActiveRecoveryFailed);
        remove_artifacts(paths);
    }
}

void test_configuration_and_missing_catalog() {
    const auto paths = paths_for("invalid");
    remove_artifacts(paths);
    assert(InterpretationDeliverySegmentRecovery::recover_primary(
               paths.base, paths.catalog).status ==
           DeliverySegmentRecoveryStatus::CatalogRestoreFailed);
    assert(InterpretationDeliverySegmentRecovery::recover_primary(
               "", paths.catalog).status ==
           DeliverySegmentRecoveryStatus::InvalidConfiguration);
    assert(InterpretationDeliverySegmentRecovery::recover_primary(
               paths.base, paths.base).status ==
           DeliverySegmentRecoveryStatus::InvalidConfiguration);
    remove_artifacts(paths);
}

}  // namespace

int main() {
    test_selects_complete_active_without_mutation();
    test_repairs_only_incomplete_active_tail();
    test_missing_active_is_never_recreated();
    test_sealed_corruption_and_writer_contention_fail_closed();
    test_configuration_and_missing_catalog();
    return 0;
}
