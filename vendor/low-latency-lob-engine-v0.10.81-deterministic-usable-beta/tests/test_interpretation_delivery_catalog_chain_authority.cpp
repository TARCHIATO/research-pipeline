#ifdef NDEBUG
#undef NDEBUG
#endif

#include <cassert>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifndef _WIN32
#include <unistd.h>
#endif

#include "core/InterpretationDeliveryCatalogChainAuthority.h"

namespace {

using namespace core::interpretation;
using namespace lob::domain;

struct Paths final {
    std::string delivery;
    std::string catalogs;
    std::string chain;
};

Paths paths_for(const char* suffix) {
#ifndef _WIN32
    const auto pid = static_cast<unsigned long long>(::getpid());
#else
    const auto pid = 0ULL;
#endif
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    const auto root =
        (std::filesystem::temp_directory_path() /
         (std::string("lob_chain_authority_") + suffix + "_" +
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
    const Paths& paths, std::uint64_t index,
    std::uint64_t generation) {
    const auto path =
        InterpretationDeliveryCatalogChainAuthority::catalog_artifact_path(
            paths.catalogs, index, generation);
    assert(path);
    return *path;
}

void cleanup(const Paths& paths) {
    for (std::uint64_t index = 0; index != 3; ++index) {
        std::filesystem::remove(segment_path(paths, index));
        const auto catalog = catalog_path(paths, index, index + 2);
        std::filesystem::remove(catalog);
        std::filesystem::remove(catalog + ".tmp");
        std::filesystem::remove(catalog + ".bak.1");
        std::filesystem::remove(catalog + ".bak.2");
    }
    std::filesystem::remove(paths.chain);
    std::filesystem::remove(paths.chain + ".tmp");
    std::filesystem::remove(paths.chain + ".bak.1");
    std::filesystem::remove(paths.chain + ".bak.2");
}

SourceIdentity source() {
    const auto session = SessionId::from_text("DLVAUTH001");
    assert(session);
    return {FeedId{10}, ChannelId{14}, *session, TradingDay{20261006}};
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

void append(
    const Paths& paths, std::uint64_t index,
    std::uint64_t sequence) {
    InterpretationDeliveryFileWriter writer(
        segment_path(paths, index), {}, DeliveryFileSyncMode::Full);
    assert(writer.is_open());
    assert(writer.append(live(sequence)));
}

DeliverySegmentDescriptor inspect(
    const Paths& paths, std::uint64_t index,
    DeliverySegmentState state,
    const lob::utils::Sha256::Digest& previous = {}) {
    const auto result = SegmentedInterpretationDelivery::inspect(
        segment_path(paths, index), index, state, previous);
    assert(result.status == SegmentedDeliveryStatus::Complete);
    assert(result.descriptor);
    return *result.descriptor;
}

std::vector<DeliverySegmentCatalogIdentity> publish_topology(
    const Paths& paths) {
    cleanup(paths);
    append(paths, 0, 100);
    const auto first = inspect(paths, 0, DeliverySegmentState::Sealed);
    append(paths, 1, 101);
    const auto second = inspect(
        paths, 1, DeliverySegmentState::Sealed, first.content_digest);
    append(paths, 2, 102);
    const auto active = inspect(
        paths, 2, DeliverySegmentState::Active, second.content_digest);
    const std::vector<DeliverySegmentCatalog> logical{
        {2, {first}}, {3, {second}}, {4, {active}}};
    std::vector<DeliverySegmentCatalogIdentity> identities;
    for (std::size_t index = 0; index < logical.size(); ++index) {
        assert(InterpretationDeliverySegmentCatalogFile::write(
            catalog_path(paths, index, logical[index].generation),
            logical[index]));
        const auto identity =
            InterpretationDeliverySegmentCatalogFile::restore_identity(
                catalog_path(
                    paths, index, logical[index].generation));
        assert(identity);
        identities.push_back(*identity);
    }
    const DeliveryCatalogChain chain{
        5,
        {
            {0, 0, 1, 2, identities[0].artifact_digest, {}},
            {1, 1, 1, 3, identities[1].artifact_digest,
             identities[0].artifact_digest},
        },
        2,
        2,
        1,
        4,
        identities[2].artifact_digest,
        identities[1].artifact_digest,
    };
    assert(InterpretationDeliveryCatalogChainFile::write(
        paths.chain, chain));
    return identities;
}

void test_primary_selection_and_active_prefix() {
    const auto paths = paths_for("selected");
    const auto identities = publish_topology(paths);
    auto selected =
        InterpretationDeliveryCatalogChainAuthority::select_primary(
            paths.delivery, paths.catalogs, paths.chain);
    assert(selected);
    assert(selected.catalog_identities == identities);
    assert(selected.observed_active->record_count == 1);
    assert(selected.active_catalog_path == catalog_path(paths, 2, 4));
    assert(selected.active_segment_path == segment_path(paths, 2));

    append(paths, 2, 103);
    selected = InterpretationDeliveryCatalogChainAuthority::select_primary(
        paths.delivery, paths.catalogs, paths.chain);
    assert(selected);
    assert(selected.catalog_identities.back().catalog.segments.back()
               .record_count == 1);
    assert(selected.observed_active->record_count == 2);
    cleanup(paths);
}

void test_failures_never_promote_backups() {
    const auto paths = paths_for("failures");
    (void)publish_topology(paths);

    std::filesystem::remove(catalog_path(paths, 1, 3));
    auto selected =
        InterpretationDeliveryCatalogChainAuthority::select_primary(
            paths.delivery, paths.catalogs, paths.chain);
    assert(!selected && selected.status ==
        DeliveryCatalogChainAuthorityStatus::CatalogRestoreFailed);
    cleanup(paths);

    (void)publish_topology(paths);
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
    selected = InterpretationDeliveryCatalogChainAuthority::select_primary(
        paths.delivery, paths.catalogs, paths.chain);
    assert(!selected && selected.status ==
        DeliveryCatalogChainAuthorityStatus::SealedTopologyMismatch);
    cleanup(paths);

    (void)publish_topology(paths);
    assert(InterpretationDeliveryCatalogChainFile::write(
        paths.chain,
        *InterpretationDeliveryCatalogChainFile::restore(paths.chain)));
    {
        std::fstream file(
            paths.chain,
            std::ios::binary | std::ios::in | std::ios::out);
        assert(file);
        file.seekp(150);
        file.put(static_cast<char>(0xff));
        assert(file);
    }
    assert(std::filesystem::exists(paths.chain + ".bak.1"));
    selected = InterpretationDeliveryCatalogChainAuthority::select_primary(
        paths.delivery, paths.catalogs, paths.chain);
    assert(!selected && selected.status ==
        DeliveryCatalogChainAuthorityStatus::ChainRestoreFailed);
    cleanup(paths);
}

void test_configuration_and_path_contract() {
    assert(!InterpretationDeliveryCatalogChainAuthority::catalog_artifact_path(
        "", 0, 1));
    assert(!InterpretationDeliveryCatalogChainAuthority::catalog_artifact_path(
        "catalog",
        InterpretationDeliveryCatalogChainAuthority::maximum_epoch_index + 1,
        1));
    assert(!InterpretationDeliveryCatalogChainAuthority::catalog_artifact_path(
        "catalog", 0, 0));
    assert(InterpretationDeliveryCatalogChainAuthority::catalog_artifact_path(
               "catalog", 12, 34) ==
           "catalog.epoch.000000000012.generation.00000000000000000034");
    const auto invalid =
        InterpretationDeliveryCatalogChainAuthority::select_primary(
            "same", "same", "chain");
    assert(!invalid && invalid.status ==
        DeliveryCatalogChainAuthorityStatus::InvalidConfiguration);
}

}  // namespace

int main() {
    test_primary_selection_and_active_prefix();
    test_failures_never_promote_backups();
    test_configuration_and_path_contract();
    return 0;
}
