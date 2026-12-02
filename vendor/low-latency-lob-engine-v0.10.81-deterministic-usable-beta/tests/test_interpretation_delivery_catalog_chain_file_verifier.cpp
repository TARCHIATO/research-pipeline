#ifdef NDEBUG
#undef NDEBUG
#endif

#include <array>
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

#include "core/InterpretationDeliveryCatalogChainFileVerifier.h"

namespace {

using namespace core::interpretation;
using namespace lob::domain;

std::string temporary_base() {
#ifndef _WIN32
    const auto pid = static_cast<unsigned long long>(::getpid());
#else
    const auto pid = 0ULL;
#endif
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    return (std::filesystem::temp_directory_path() /
            ("lob_chain_files_" + std::to_string(pid) + "_" +
             std::to_string(nonce))).string();
}

std::string segment_path(const std::string& base, std::uint64_t index) {
    const auto path =
        SegmentedInterpretationDelivery::segment_path(base, index);
    assert(path);
    return *path;
}

SourceIdentity source() {
    const auto session = SessionId::from_text("DLVFILE001");
    assert(session);
    return {FeedId{9}, ChannelId{13}, *session, TradingDay{20261006}};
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

void write_record(
    const std::string& base, std::uint64_t index,
    std::uint64_t sequence) {
    InterpretationDeliveryFileWriter writer(
        segment_path(base, index), {}, DeliveryFileSyncMode::Full);
    assert(writer.is_open());
    assert(writer.append(live(sequence)));
}

DeliverySegmentDescriptor inspect(
    const std::string& base, std::uint64_t index,
    DeliverySegmentState state,
    const lob::utils::Sha256::Digest& previous = {}) {
    const auto result = SegmentedInterpretationDelivery::inspect(
        segment_path(base, index), index, state, previous);
    assert(result.status == SegmentedDeliveryStatus::Complete);
    assert(result.descriptor);
    return *result.descriptor;
}

DeliverySegmentCatalogIdentity identity(DeliverySegmentCatalog catalog) {
    const auto artifact =
        InterpretationDeliverySegmentCatalogCodec::artifact_digest(catalog);
    assert(artifact);
    return {std::move(catalog), *artifact};
}

std::vector<DeliverySegmentCatalogIdentity> catalogs(
    const std::string& base) {
    write_record(base, 0, 100);
    const auto first = inspect(base, 0, DeliverySegmentState::Sealed);
    write_record(base, 1, 101);
    const auto second = inspect(
        base, 1, DeliverySegmentState::Sealed, first.content_digest);
    write_record(base, 2, 102);
    const auto active = inspect(
        base, 2, DeliverySegmentState::Active, second.content_digest);
    return {
        identity({2, {first}}),
        identity({3, {second}}),
        identity({4, {active}}),
    };
}

DeliveryCatalogChain chain_for(
    const std::vector<DeliverySegmentCatalogIdentity>& values) {
    return {
        5,
        {
            {0, 0, 1, 2, values[0].artifact_digest, {}},
            {1, 1, 1, 3, values[1].artifact_digest,
             values[0].artifact_digest},
        },
        2,
        2,
        1,
        4,
        values[2].artifact_digest,
        values[1].artifact_digest,
    };
}

void cleanup(const std::string& base) {
    for (std::uint64_t index = 0; index != 3; ++index)
        std::filesystem::remove(segment_path(base, index));
}

void test_exact_read_only_verification() {
    const auto base = temporary_base();
    cleanup(base);
    auto values = catalogs(base);
    const auto chain = chain_for(values);
    std::array<std::uintmax_t, 3> sizes{};
    std::array<std::filesystem::file_time_type, 3> write_times{};
    for (std::uint64_t index = 0; index != 3; ++index) {
        sizes[index] = std::filesystem::file_size(segment_path(base, index));
        write_times[index] =
            std::filesystem::last_write_time(segment_path(base, index));
    }

    auto result =
        InterpretationDeliveryCatalogChainFileVerifier::verify_exact(
            base, chain, values);
    assert(result);
    assert(result.segments_verified == 3);
    assert(result.graph.catalogs_verified == 3);
    for (std::uint64_t index = 0; index != 3; ++index) {
        assert(std::filesystem::file_size(segment_path(base, index)) ==
               sizes[index]);
        assert(std::filesystem::last_write_time(segment_path(base, index)) ==
               write_times[index]);
    }

    result = InterpretationDeliveryCatalogChainFileVerifier::verify_exact(
        "", chain, values);
    assert(!result && result.status ==
        DeliveryCatalogChainFileStatus::InvalidConfiguration);

    auto invalid_chain = chain;
    invalid_chain.active_catalog_digest[0] ^= 1;
    result = InterpretationDeliveryCatalogChainFileVerifier::verify_exact(
        base, invalid_chain, values);
    assert(!result && result.status ==
        DeliveryCatalogChainFileStatus::ArtifactGraphInvalid);

    write_record(base, 2, 103);
    result = InterpretationDeliveryCatalogChainFileVerifier::verify_exact(
        base, chain, values);
    assert(!result && result.status ==
        DeliveryCatalogChainFileStatus::SegmentDescriptorMismatch);
    assert(result.failed_catalog_index == 2);
    assert(result.failed_segment_index == 2);
    assert(result.segments_verified == 2);

    std::filesystem::remove(segment_path(base, 1));
    result = InterpretationDeliveryCatalogChainFileVerifier::verify_exact(
        base, chain, values);
    assert(!result && result.status ==
        DeliveryCatalogChainFileStatus::MissingSegment);
    assert(result.failed_catalog_index == 1);
    assert(result.failed_segment_index == 1);
    assert(result.segments_verified == 1);
    cleanup(base);
}

void test_physical_corruption_fails_closed() {
    const auto base = temporary_base();
    cleanup(base);
    const auto values = catalogs(base);
    const auto chain = chain_for(values);
    {
        std::fstream file(
            segment_path(base, 0),
            std::ios::binary | std::ios::in | std::ios::out);
        assert(file);
        const auto byte = file.get();
        assert(byte != std::char_traits<char>::eof());
        file.seekp(0);
        file.put(static_cast<char>(byte ^ 1));
        assert(file);
    }
    const auto result =
        InterpretationDeliveryCatalogChainFileVerifier::verify_exact(
            base, chain, values);
    assert(!result);
    assert(result.status == DeliveryCatalogChainFileStatus::SegmentInvalid);
    assert(result.failed_catalog_index == 0);
    assert(result.failed_segment_index == 0);
    assert(result.segments_verified == 0);
    cleanup(base);
}

}  // namespace

int main() {
    test_exact_read_only_verification();
    test_physical_corruption_fails_closed();
    return 0;
}
