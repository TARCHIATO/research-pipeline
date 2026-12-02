#include "core/InterpretationDeliveryCatalogEpochTransition.h"

#include <limits>
#include <utility>

namespace core::interpretation {
namespace {

using Status = DeliveryCatalogEpochTransitionStatus;

DeliveryCatalogEpochTransitionPlan failure(Status status) noexcept {
    DeliveryCatalogEpochTransitionPlan result;
    result.status = status;
    return result;
}

std::optional<DeliverySegmentCatalogIdentity> identity(
    DeliverySegmentCatalog catalog,
    const DeliverySegmentCatalogCodecLimits& limits) {
    const auto digest =
        InterpretationDeliverySegmentCatalogCodec::artifact_digest(
            catalog, limits);
    if (!digest) return std::nullopt;
    return DeliverySegmentCatalogIdentity{
        std::move(catalog), *digest};
}

bool compatible_observation(
    const DeliverySegmentDescriptor& published,
    const DeliverySegmentDescriptor& observed) noexcept {
    if (published.segment_index != observed.segment_index ||
        published.state != DeliverySegmentState::Active ||
        observed.state != DeliverySegmentState::Active ||
        published.previous_segment_digest !=
            observed.previous_segment_digest ||
        observed.committed_bytes < published.committed_bytes ||
        observed.record_count < published.record_count ||
        observed.transaction_count < published.transaction_count)
        return false;
    if (published.record_count == 0) return true;
    return observed.first_source == published.first_source &&
           observed.first_kinetic_sequence ==
               published.first_kinetic_sequence &&
           observed.starts_with_snapshot == published.starts_with_snapshot;
}

}  // namespace

DeliveryCatalogEpochTransitionPlan
InterpretationDeliveryCatalogEpochTransition::prepare(
    const DeliveryCatalogChainAuthoritySelection& authority,
    const DeliveryCatalogChainVerificationLimits& limits) noexcept {
    try {
        if (!authority || !authority.chain_identity ||
            authority.catalog_identities.empty() ||
            !authority.observed_active)
            return failure(Status::InvalidAuthority);
        const auto& current_chain = authority.chain_identity->chain;
        if (!InterpretationDeliveryCatalogChainVerifier::verify(
                current_chain, authority.catalog_identities, limits))
            return failure(Status::InvalidAuthority);
        const auto& active_identity = authority.catalog_identities.back();
        const auto& active_catalog = active_identity.catalog;
        if (active_catalog.segments.empty() ||
            active_catalog.segments.back().state !=
                DeliverySegmentState::Active ||
            !compatible_observation(
                active_catalog.segments.back(),
                *authority.observed_active))
            return failure(Status::InvalidAuthority);

        const auto capacity =
            InterpretationDeliverySegmentCatalogCodec::maximum_segment_count(
                limits.catalog);
        if (capacity == 0)
            return failure(Status::LimitExceeded);
        if (active_catalog.segments.size() != capacity)
            return failure(Status::ActiveCatalogNotAtCapacity);
        if (authority.observed_active->record_count == 0 ||
            authority.observed_active->committed_bytes == 0)
            return failure(Status::ActiveSegmentEmpty);
        if (current_chain.generation ==
                std::numeric_limits<std::uint64_t>::max() ||
            active_catalog.generation ==
                std::numeric_limits<std::uint64_t>::max() ||
            current_chain.active_epoch_index ==
                InterpretationDeliveryCatalogChainAuthority::
                    maximum_epoch_index ||
            authority.observed_active->segment_index ==
                SegmentedInterpretationDelivery::maximum_segment_index)
            return failure(Status::IdentifierExhausted);

        auto sealed = active_catalog;
        ++sealed.generation;
        sealed.segments.back() = *authority.observed_active;
        sealed.segments.back().state = DeliverySegmentState::Sealed;
        auto sealed_identity = identity(std::move(sealed), limits.catalog);
        if (!sealed_identity)
            return failure(Status::LimitExceeded);

        lob::utils::Sha256 empty_hash;
        DeliverySegmentDescriptor successor;
        successor.segment_index =
            authority.observed_active->segment_index + 1;
        successor.state = DeliverySegmentState::Active;
        successor.content_digest = empty_hash.finish();
        successor.previous_segment_digest =
            authority.observed_active->content_digest;
        auto next_identity = identity(
            DeliverySegmentCatalog{1, {successor}}, limits.catalog);
        if (!next_identity)
            return failure(Status::LimitExceeded);

        auto proposed_chain = current_chain;
        ++proposed_chain.generation;
        proposed_chain.sealed_epochs.push_back({
            current_chain.active_epoch_index,
            current_chain.active_first_segment_index,
            current_chain.active_segment_count,
            sealed_identity->catalog.generation,
            sealed_identity->artifact_digest,
            current_chain.active_previous_catalog_digest,
        });
        ++proposed_chain.active_epoch_index;
        proposed_chain.active_first_segment_index = successor.segment_index;
        proposed_chain.active_segment_count = 1;
        proposed_chain.active_catalog_generation =
            next_identity->catalog.generation;
        proposed_chain.active_catalog_digest =
            next_identity->artifact_digest;
        proposed_chain.active_previous_catalog_digest =
            sealed_identity->artifact_digest;
        const auto proposed_digest =
            InterpretationDeliveryCatalogChainCodec::artifact_digest(
                proposed_chain, limits.chain);
        if (!proposed_digest)
            return failure(Status::LimitExceeded);

        std::vector<DeliverySegmentCatalogIdentity> graph{
            authority.catalog_identities.begin(),
            authority.catalog_identities.end() - 1};
        graph.push_back(*sealed_identity);
        graph.push_back(*next_identity);
        if (!InterpretationDeliveryCatalogChainVerifier::verify(
                proposed_chain, graph, limits))
            return failure(Status::ProposalInvalid);

        DeliveryCatalogEpochTransitionPlan result;
        result.status = Status::Prepared;
        result.sealed_catalog = std::move(sealed_identity);
        result.next_active_catalog = std::move(next_identity);
        result.proposed_chain = DeliveryCatalogChainIdentity{
            std::move(proposed_chain), *proposed_digest};
        result.proposed_catalog_graph = std::move(graph);
        return result;
    } catch (...) {
        return failure(Status::LimitExceeded);
    }
}

}  // namespace core::interpretation
