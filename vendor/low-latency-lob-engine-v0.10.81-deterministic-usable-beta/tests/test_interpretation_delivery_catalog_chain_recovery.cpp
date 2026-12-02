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

#include "core/InterpretationDeliveryCatalogChainBootstrap.h"
#include "core/InterpretationDeliveryCatalogChainRecovery.h"
#include "core/InterpretationDeliveryCatalogChainRotationTransaction.h"
#include "core/InterpretationDeliveryFile.h"
#include "core/InterpretationDeliverySegmentRotation.h"

namespace {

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
         (std::string("lob_chain_recovery_") + label + "_" +
          std::to_string(pid) + "_" + std::to_string(nonce))).string();
    return {root + ".delivery", root + ".catalogs", root + ".chain"};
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
    const auto session = SessionId::from_text("CHNRECOV01");
    assert(session);
    return {FeedId{18}, ChannelId{42}, *session, TradingDay{20261008}};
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

InterpretationDeliveryRecord snapshot_begin(std::uint64_t sequence) {
    InterpretationDeliveryRecord value{};
    value.type = DeliveryRecordType::SnapshotBegin;
    value.transaction_id = 87;
    value.snapshot_header.source = source();
    value.snapshot_header.last_kinetic_sequence = sequence;
    value.snapshot_header.validity = StateValidity::Valid;
    return value;
}

void bootstrap(const Paths& paths) {
    cleanup(paths);
    assert(InterpretationDeliveryCatalogChainBootstrap::initialize(
        paths.delivery, paths.catalogs, paths.chain, {}, 2, limits()));
}

void test_selects_complete_active_without_mutation() {
    const auto paths = paths_for("complete");
    bootstrap(paths);
    {
        InterpretationDeliveryFileWriter writer(
            segment_path(paths, 0), {}, DeliveryFileSyncMode::Full);
        assert(writer.is_open());
        assert(writer.append(live(1)));
    }
    const auto before = std::filesystem::file_size(segment_path(paths, 0));
    const auto recovered =
        InterpretationDeliveryCatalogChainRecovery::recover_primary(
            paths.delivery, paths.catalogs, paths.chain, limits());
    assert(recovered && !recovered.repaired());
    assert(recovered.status == DeliveryCatalogChainRecoveryStatus::Selected);
    assert(recovered.selection->observed_active->record_count == 1);
    assert(std::filesystem::file_size(segment_path(paths, 0)) == before);
    cleanup(paths);
}

void test_repairs_only_incomplete_active_tail() {
    const auto paths = paths_for("tail");
    bootstrap(paths);
    {
        InterpretationDeliveryFileWriter writer(
            segment_path(paths, 0), {}, DeliveryFileSyncMode::Full);
        assert(writer.is_open());
        assert(writer.append(live(1)));
        assert(writer.append(snapshot_begin(1)));
    }
    assert(InterpretationDeliveryFileScanner::scan(segment_path(paths, 0))
               .status == DeliveryFileScanStatus::IncompleteTransaction);
    const auto recovered =
        InterpretationDeliveryCatalogChainRecovery::recover_primary(
            paths.delivery, paths.catalogs, paths.chain, limits());
    assert(recovered && recovered.repaired());
    assert(recovered.selection->observed_active->record_count == 1);
    assert(recovered.selection->observed_active->last_kinetic_sequence == 1);
    assert(InterpretationDeliveryFileScanner::scan(segment_path(paths, 0))
               .status == DeliveryFileScanStatus::Complete);
    cleanup(paths);
}

void test_missing_active_and_sealed_corruption_fail_closed() {
    {
        const auto paths = paths_for("missing");
        bootstrap(paths);
        std::filesystem::remove(segment_path(paths, 0));
        const auto recovered =
            InterpretationDeliveryCatalogChainRecovery::recover_primary(
                paths.delivery, paths.catalogs, paths.chain, limits());
        assert(!recovered);
        assert(recovered.status ==
               DeliveryCatalogChainRecoveryStatus::ActiveRecoveryFailed);
        assert(!std::filesystem::exists(segment_path(paths, 0)));
        cleanup(paths);
    }
    {
        const auto paths = paths_for("busy");
        bootstrap(paths);
        InterpretationDeliveryFileWriter writer(
            segment_path(paths, 0), {}, DeliveryFileSyncMode::Full);
        assert(writer.is_open());
        const auto recovered =
            InterpretationDeliveryCatalogChainRecovery::recover_primary(
                paths.delivery, paths.catalogs, paths.chain, limits());
        assert(!recovered);
        assert(recovered.status ==
               DeliveryCatalogChainRecoveryStatus::ActiveRecoveryFailed);
        cleanup(paths);
    }
    {
        const auto paths = paths_for("sealed");
        bootstrap(paths);
        {
            InterpretationDeliveryFileWriter writer(
                segment_path(paths, 0), {}, DeliveryFileSyncMode::Full);
            assert(writer.is_open());
            assert(writer.append(live(1)));
        }
        assert(InterpretationDeliveryCatalogChainRotationTransaction::execute(
            paths.delivery, paths.catalogs, paths.chain, 2, limits()));
        {
            std::fstream file(
                segment_path(paths, 0),
                std::ios::binary | std::ios::in | std::ios::out);
            assert(file);
            const auto byte = file.get();
            assert(byte != std::char_traits<char>::eof());
            file.seekp(0);
            file.put(static_cast<char>(byte ^ 1));
            assert(file);
        }
        const auto recovered =
            InterpretationDeliveryCatalogChainRecovery::recover_primary(
                paths.delivery, paths.catalogs, paths.chain, limits());
        assert(!recovered);
        assert(recovered.status ==
               DeliveryCatalogChainRecoveryStatus::SealedTopologyMismatch);
        cleanup(paths);
    }
}

void test_configuration_and_missing_chain() {
    const auto paths = paths_for("invalid");
    cleanup(paths);
    assert(InterpretationDeliveryCatalogChainRecovery::recover_primary(
               paths.delivery, paths.catalogs, paths.chain, limits()).status ==
           DeliveryCatalogChainRecoveryStatus::ChainRestoreFailed);
    assert(InterpretationDeliveryCatalogChainRecovery::recover_primary(
               "", paths.catalogs, paths.chain, limits()).status ==
           DeliveryCatalogChainRecoveryStatus::InvalidConfiguration);
    assert(InterpretationDeliveryCatalogChainRecovery::recover_primary(
               paths.delivery, paths.delivery, paths.chain, limits()).status ==
           DeliveryCatalogChainRecoveryStatus::InvalidConfiguration);
    cleanup(paths);
}

}  // namespace

int main() {
    test_selects_complete_active_without_mutation();
    test_repairs_only_incomplete_active_tail();
    test_missing_active_and_sealed_corruption_fail_closed();
    test_configuration_and_missing_chain();
    return 0;
}
