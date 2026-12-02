#include "core/InterpretationDeliveryCatalogChainRotation.h"

#include <limits>
#include <utility>

namespace core::interpretation {
namespace {

using Status = DeliveryCatalogChainRotationStatus;

DeliveryCatalogChainRotationPlan failure(Status status) noexcept {
    DeliveryCatalogChainRotationPlan result;
    result.status = status;
    return result;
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

DeliveryCatalogChainRotationPlan
InterpretationDeliveryCatalogChainRotation::prepare(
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
        if (capacity == 0) return failure(Status::LimitExceeded);
        if (active_catalog.segments.size() >= capacity)
            return failure(Status::ActiveCatalogAtCapacity);
        if (authority.observed_active->record_count == 0 ||
            authority.observed_active->committed_bytes == 0)
            return failure(Status::ActiveSegmentEmpty);
        if (current_chain.generation ==
                std::numeric_limits<std::uint64_t>::max() ||
            active_catalog.generation ==
                std::numeric_limits<std::uint64_t>::max() ||
            authority.observed_active->segment_index ==
                SegmentedInterpretationDelivery::maximum_segment_index ||
            current_chain.active_segment_count ==
                std::numeric_limits<std::uint64_t>::max())
            return failure(Status::IdentifierExhausted);

        auto proposed_catalog = active_catalog;
        ++proposed_catalog.generation;
        proposed_catalog.segments.back() = *authority.observed_active;
        proposed_catalog.segments.back().state =
            DeliverySegmentState::Sealed;
        lob::utils::Sha256 empty_hash;
        DeliverySegmentDescriptor successor;
        successor.segment_index =
            authority.observed_active->segment_index + 1;
        successor.state = DeliverySegmentState::Active;
        successor.content_digest = empty_hash.finish();
        successor.previous_segment_digest =
            authority.observed_active->content_digest;
        proposed_catalog.segments.push_back(successor);
        const auto catalog_digest =
            InterpretationDeliverySegmentCatalogCodec::artifact_digest(
                proposed_catalog, limits.catalog);
        if (!catalog_digest) return failure(Status::LimitExceeded);
        DeliverySegmentCatalogIdentity proposed_catalog_identity{
            std::move(proposed_catalog), *catalog_digest};

        auto proposed_chain = current_chain;
        ++proposed_chain.generation;
        ++proposed_chain.active_segment_count;
        proposed_chain.active_catalog_generation =
            proposed_catalog_identity.catalog.generation;
        proposed_chain.active_catalog_digest =
            proposed_catalog_identity.artifact_digest;
        const auto chain_digest =
            InterpretationDeliveryCatalogChainCodec::artifact_digest(
                proposed_chain, limits.chain);
        if (!chain_digest) return failure(Status::LimitExceeded);

        auto graph = authority.catalog_identities;
        graph.back() = proposed_catalog_identity;
        if (!InterpretationDeliveryCatalogChainVerifier::verify(
                proposed_chain, graph, limits))
            return failure(Status::ProposalInvalid);

        DeliveryCatalogChainRotationPlan result;
        result.status = Status::Prepared;
        result.proposed_active_catalog =
            std::move(proposed_catalog_identity);
        result.proposed_chain = DeliveryCatalogChainIdentity{
            std::move(proposed_chain), *chain_digest};
        result.proposed_catalog_graph = std::move(graph);
        return result;
    } catch (...) {
        return failure(Status::LimitExceeded);
    }
}

}  // namespace core::interpretation
