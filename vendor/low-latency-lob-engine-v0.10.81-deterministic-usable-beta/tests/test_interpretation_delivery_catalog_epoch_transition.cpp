#ifdef NDEBUG
#undef NDEBUG
#endif

#include <cassert>
#include <cstdint>
#include <limits>

#include "core/InterpretationDeliveryCatalogEpochTransition.h"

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
    const auto session = SessionId::from_text("DLVEPOCH01");
    assert(session);
    return {FeedId{11}, ChannelId{15}, *session, TradingDay{20261006}};
}

DeliverySegmentDescriptor segment(
    std::uint64_t index, DeliverySegmentState state,
    std::uint64_t sequence, const Digest& content,
    const Digest& previous, bool snapshot = false) {
    DeliverySegmentDescriptor value;
    value.segment_index = index;
    value.state = state;
    value.committed_bytes = 256;
    value.record_count = 1;
    value.first_source = value.last_source = source();
    value.first_kinetic_sequence = value.last_kinetic_sequence = sequence;
    value.starts_with_snapshot = snapshot;
    value.content_digest = content;
    value.previous_segment_digest = previous;
    return value;
}

DeliverySegmentCatalogIdentity identity(DeliverySegmentCatalog catalog) {
    const auto artifact =
        InterpretationDeliverySegmentCatalogCodec::artifact_digest(catalog);
    assert(artifact);
    return {std::move(catalog), *artifact};
}

DeliveryCatalogChainAuthoritySelection authority() {
    const auto first = digest(1);
    const auto second = digest(41);
    const auto third = digest(81);
    auto historical = identity({2, {
        segment(0, DeliverySegmentState::Sealed, 100, first, {}, true)}});
    auto active = identity({3, {
        segment(1, DeliverySegmentState::Sealed, 101, second, first),
        segment(2, DeliverySegmentState::Active, 102, third, second)}});
    DeliveryCatalogChain chain{
        5,
        {{0, 0, 1, 2, historical.artifact_digest, {}}},
        1, 1, 2, 3, active.artifact_digest, historical.artifact_digest};
    const auto chain_digest =
        InterpretationDeliveryCatalogChainCodec::artifact_digest(chain);
    assert(chain_digest);
    DeliveryCatalogChainAuthoritySelection result;
    result.status = DeliveryCatalogChainAuthorityStatus::Selected;
    result.chain_identity = DeliveryCatalogChainIdentity{
        std::move(chain), *chain_digest};
    result.catalog_identities = {historical, active};
    result.observed_active = active.catalog.segments.back();
    result.active_catalog_path = "catalog";
    result.active_segment_path = "segment";
    return result;
}

DeliveryCatalogChainVerificationLimits two_segment_limits() {
    DeliveryCatalogChainVerificationLimits limits;
    limits.catalog.delivery.maximum_segments = 2;
    limits.catalog.maximum_catalog_bytes =
        InterpretationDeliverySegmentCatalogCodec::header_size +
        2 * InterpretationDeliverySegmentCatalogCodec::descriptor_size +
        InterpretationDeliverySegmentCatalogCodec::footer_size;
    return limits;
}

void test_deterministic_copy_on_write_plan() {
    const auto selected = authority();
    const auto limits = two_segment_limits();
    const auto first =
        InterpretationDeliveryCatalogEpochTransition::prepare(
            selected, limits);
    const auto second =
        InterpretationDeliveryCatalogEpochTransition::prepare(
            selected, limits);
    assert(first && second);
    assert(first.sealed_catalog == second.sealed_catalog);
    assert(first.next_active_catalog == second.next_active_catalog);
    assert(first.proposed_chain == second.proposed_chain);
    assert(first.proposed_catalog_graph == second.proposed_catalog_graph);

    assert(first.sealed_catalog->catalog.generation == 4);
    assert(first.sealed_catalog->catalog.segments.size() == 2);
    assert(first.sealed_catalog->catalog.segments.back().state ==
           DeliverySegmentState::Sealed);
    assert(first.next_active_catalog->catalog.generation == 1);
    assert(first.next_active_catalog->catalog.segments.size() == 1);
    assert(first.next_active_catalog->catalog.segments.front().segment_index ==
           3);
    assert(first.proposed_chain->chain.generation == 6);
    assert(first.proposed_chain->chain.sealed_epochs.size() == 2);
    assert(first.proposed_chain->chain.active_epoch_index == 2);
    assert(first.proposed_chain->chain.active_first_segment_index == 3);
    assert(first.proposed_catalog_graph.size() == 3);
    assert(InterpretationDeliveryCatalogChainVerifier::verify(
        first.proposed_chain->chain,
        first.proposed_catalog_graph, limits));
}

void test_preconditions_fail_closed() {
    auto selected = authority();
    auto limits = two_segment_limits();
    limits.catalog.delivery.maximum_segments = 3;
    limits.catalog.maximum_catalog_bytes +=
        InterpretationDeliverySegmentCatalogCodec::descriptor_size;
    auto result = InterpretationDeliveryCatalogEpochTransition::prepare(
        selected, limits);
    assert(!result && result.status ==
        DeliveryCatalogEpochTransitionStatus::ActiveCatalogNotAtCapacity);

    selected = authority();
    DeliverySegmentDescriptor empty;
    empty.segment_index = 2;
    empty.state = DeliverySegmentState::Active;
    empty.content_digest = lob::utils::Sha256{}.finish();
    empty.previous_segment_digest =
        selected.catalog_identities.back().catalog.segments.front()
            .content_digest;
    auto empty_catalog = selected.catalog_identities.back().catalog;
    empty_catalog.segments.back() = empty;
    selected.catalog_identities.back() = identity(std::move(empty_catalog));
    selected.chain_identity->chain.active_catalog_digest =
        selected.catalog_identities.back().artifact_digest;
    const auto empty_chain_digest =
        InterpretationDeliveryCatalogChainCodec::artifact_digest(
            selected.chain_identity->chain);
    assert(empty_chain_digest);
    selected.chain_identity->artifact_digest = *empty_chain_digest;
    selected.observed_active = empty;
    result = InterpretationDeliveryCatalogEpochTransition::prepare(
        selected, two_segment_limits());
    assert(!result && result.status ==
        DeliveryCatalogEpochTransitionStatus::ActiveSegmentEmpty);

    selected = authority();
    selected.chain_identity->chain.generation =
        std::numeric_limits<std::uint64_t>::max();
    const auto chain_digest =
        InterpretationDeliveryCatalogChainCodec::artifact_digest(
            selected.chain_identity->chain);
    assert(chain_digest);
    selected.chain_identity->artifact_digest = *chain_digest;
    result = InterpretationDeliveryCatalogEpochTransition::prepare(
        selected, two_segment_limits());
    assert(!result && result.status ==
        DeliveryCatalogEpochTransitionStatus::IdentifierExhausted);

    selected = authority();
    selected.status =
        DeliveryCatalogChainAuthorityStatus::ArtifactGraphMismatch;
    result = InterpretationDeliveryCatalogEpochTransition::prepare(
        selected, two_segment_limits());
    assert(!result && result.status ==
        DeliveryCatalogEpochTransitionStatus::InvalidAuthority);
}

}  // namespace

int main() {
    test_deterministic_copy_on_write_plan();
    test_preconditions_fail_closed();
    return 0;
}
