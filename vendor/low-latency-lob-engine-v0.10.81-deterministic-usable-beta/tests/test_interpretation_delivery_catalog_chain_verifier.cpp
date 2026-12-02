#ifdef NDEBUG
#undef NDEBUG
#endif

#include <cassert>
#include <cstdint>
#include <vector>

#include "core/InterpretationDeliveryCatalogChainVerifier.h"

namespace {

using namespace core::interpretation;
using namespace lob::domain;
using Digest = lob::utils::Sha256::Digest;

Digest digest(std::uint8_t seed) {
    Digest value{};
    for (std::size_t index = 0; index < value.size(); ++index)
        value[index] = static_cast<std::uint8_t>(seed + index);
    return value;
}

SourceIdentity source() {
    const auto session = SessionId::from_text("DLVCHAIN01");
    assert(session);
    return {FeedId{7}, ChannelId{11}, *session, TradingDay{20261006}};
}

DeliverySegmentDescriptor populated(
    std::uint64_t index, DeliverySegmentState state,
    std::uint64_t sequence, const Digest& content, const Digest& previous,
    bool starts_with_snapshot = false) {
    DeliverySegmentDescriptor segment;
    segment.segment_index = index;
    segment.state = state;
    segment.committed_bytes = 256;
    segment.record_count = 1;
    segment.first_source = source();
    segment.last_source = source();
    segment.first_kinetic_sequence = sequence;
    segment.last_kinetic_sequence = sequence;
    segment.starts_with_snapshot = starts_with_snapshot;
    segment.content_digest = content;
    segment.previous_segment_digest = previous;
    return segment;
}

DeliverySegmentDescriptor empty_active(
    std::uint64_t index, const Digest& previous) {
    DeliverySegmentDescriptor segment;
    segment.segment_index = index;
    segment.state = DeliverySegmentState::Active;
    segment.content_digest = lob::utils::Sha256{}.finish();
    segment.previous_segment_digest = previous;
    return segment;
}

DeliverySegmentCatalogIdentity identity(DeliverySegmentCatalog catalog) {
    const auto artifact =
        InterpretationDeliverySegmentCatalogCodec::artifact_digest(catalog);
    assert(artifact);
    return {std::move(catalog), *artifact};
}

std::vector<DeliverySegmentCatalogIdentity> catalogs() {
    const auto first = digest(1);
    const auto second = digest(41);
    const auto third = digest(81);
    const auto fourth = digest(121);
    std::vector<DeliverySegmentCatalogIdentity> result;
    result.push_back(identity({
        2,
        {populated(0, DeliverySegmentState::Sealed, 100, first, {}, true),
         populated(1, DeliverySegmentState::Sealed, 101, second, first)}}));
    result.push_back(identity({
        3,
        {populated(2, DeliverySegmentState::Sealed, 102, third, second)}}));
    result.push_back(identity({
        4,
        {populated(3, DeliverySegmentState::Sealed, 103, fourth, third),
         empty_active(4, fourth)}}));
    return result;
}

DeliveryCatalogChain chain_for(
    const std::vector<DeliverySegmentCatalogIdentity>& values) {
    assert(values.size() == 3);
    return {
        9,
        {
            {0, 0, 2, values[0].catalog.generation,
             values[0].artifact_digest, {}},
            {1, 2, 1, values[1].catalog.generation,
             values[1].artifact_digest, values[0].artifact_digest},
        },
        2,
        3,
        2,
        values[2].catalog.generation,
        values[2].artifact_digest,
        values[1].artifact_digest,
    };
}

void test_complete_graph() {
    const auto values = catalogs();
    const auto result =
        InterpretationDeliveryCatalogChainVerifier::verify(
            chain_for(values), values);
    assert(result);
    assert(result.catalogs_verified == 3);
    assert(result.segments_verified == 5);
    assert(result.total_bytes == 4 * 256);
    assert(result.total_records == 4);
    assert(result.total_transactions == 0);
}

void test_empty_active_epoch_is_valid() {
    auto values = catalogs();
    const auto previous =
        values[1].catalog.segments.back().content_digest;
    values[2] = identity({4, {empty_active(3, previous)}});
    auto chain = chain_for(values);
    chain.active_segment_count = 1;
    const auto result =
        InterpretationDeliveryCatalogChainVerifier::verify(chain, values);
    assert(result);
    assert(result.catalogs_verified == 3);
    assert(result.segments_verified == 4);
    assert(result.total_records == 3);
}

void test_chain_and_catalog_identity_fail_closed() {
    auto values = catalogs();
    auto chain = chain_for(values);
    chain.active_first_segment_index = 4;
    auto result = InterpretationDeliveryCatalogChainVerifier::verify(
        chain, values);
    assert(!result && result.status ==
        DeliveryCatalogChainVerificationStatus::ChainInvalid);
    assert(result.chain_error ==
           DeliveryCatalogChainError::ContinuityViolation);

    chain = chain_for(values);
    result = InterpretationDeliveryCatalogChainVerifier::verify(
        chain, std::span<const DeliverySegmentCatalogIdentity>{values}.first(2));
    assert(!result && result.status ==
        DeliveryCatalogChainVerificationStatus::CatalogCountMismatch);

    values = catalogs();
    chain = chain_for(values);
    ++values[1].catalog.generation;
    result = InterpretationDeliveryCatalogChainVerifier::verify(chain, values);
    assert(!result && result.status ==
        DeliveryCatalogChainVerificationStatus::CatalogGenerationMismatch);

    values = catalogs();
    chain = chain_for(values);
    values[1].artifact_digest[0] ^= 1;
    result = InterpretationDeliveryCatalogChainVerifier::verify(chain, values);
    assert(!result && result.status ==
        DeliveryCatalogChainVerificationStatus::CatalogDigestMismatch);
}

void test_ranges_states_and_cross_epoch_continuity() {
    auto values = catalogs();
    auto chain = chain_for(values);
    chain.active_first_segment_index = 2;
    chain.sealed_epochs[1].segment_count = 0;
    auto result = InterpretationDeliveryCatalogChainVerifier::verify(
        chain, values);
    assert(!result && result.status ==
        DeliveryCatalogChainVerificationStatus::ChainInvalid);

    values = catalogs();
    values[0].catalog.segments.back().state = DeliverySegmentState::Active;
    values[0] = identity(std::move(values[0].catalog));
    chain = chain_for(values);
    result = InterpretationDeliveryCatalogChainVerifier::verify(chain, values);
    assert(!result && result.status ==
        DeliveryCatalogChainVerificationStatus::CatalogStateMismatch);

    values = catalogs();
    values[1].catalog.segments.front().previous_segment_digest = digest(201);
    values[1] = identity(std::move(values[1].catalog));
    chain = chain_for(values);
    result = InterpretationDeliveryCatalogChainVerifier::verify(chain, values);
    assert(!result && result.status ==
        DeliveryCatalogChainVerificationStatus::SegmentContinuityViolation);

    values = catalogs();
    values[1].catalog.segments.front().first_kinetic_sequence = 105;
    values[1].catalog.segments.front().last_kinetic_sequence = 105;
    values[1] = identity(std::move(values[1].catalog));
    chain = chain_for(values);
    result = InterpretationDeliveryCatalogChainVerifier::verify(chain, values);
    assert(!result && result.status ==
        DeliveryCatalogChainVerificationStatus::SegmentContinuityViolation);
}

void test_global_resource_limit() {
    const auto values = catalogs();
    DeliveryCatalogChainVerificationLimits limits;
    limits.maximum_total_bytes = 4 * 256 - 1;
    const auto result =
        InterpretationDeliveryCatalogChainVerifier::verify(
            chain_for(values), values, limits);
    assert(!result && result.status ==
        DeliveryCatalogChainVerificationStatus::LimitExceeded);
    assert(result.failed_catalog_index == 2);
}

}  // namespace

int main() {
    test_complete_graph();
    test_empty_active_epoch_is_valid();
    test_chain_and_catalog_identity_fail_closed();
    test_ranges_states_and_cross_epoch_continuity();
    test_global_resource_limit();
    return 0;
}
