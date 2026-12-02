#include "core/InterpretationDeliveryCatalogChainVerifier.h"

#include <algorithm>
#include <limits>

namespace core::interpretation {
namespace {

using Status = DeliveryCatalogChainVerificationStatus;
using Digest = lob::utils::Sha256::Digest;

DeliveryCatalogChainVerification failure(
    Status status, std::size_t index = std::numeric_limits<std::size_t>::max(),
    DeliveryCatalogChainError chain_error =
        DeliveryCatalogChainError::None) noexcept {
    DeliveryCatalogChainVerification result;
    result.status = status;
    result.chain_error = chain_error;
    result.failed_catalog_index = index;
    return result;
}

bool checked_add(
    std::uint64_t value, std::uint64_t maximum,
    std::uint64_t& total) noexcept {
    if (value > maximum || total > maximum - value) return false;
    total += value;
    return true;
}

bool cross_catalog_sequence_continuity(
    const DeliverySegmentDescriptor& previous,
    const DeliverySegmentDescriptor& current) noexcept {
    if (current.record_count == 0) return true;
    if (current.starts_with_snapshot) return true;
    return previous.last_source && previous.last_kinetic_sequence &&
           current.first_source && current.first_kinetic_sequence &&
           *previous.last_source == *current.first_source &&
           *previous.last_kinetic_sequence !=
               std::numeric_limits<std::uint64_t>::max() &&
           *current.first_kinetic_sequence ==
               *previous.last_kinetic_sequence + 1;
}

}  // namespace

DeliveryCatalogChainVerification
InterpretationDeliveryCatalogChainVerifier::verify(
    const DeliveryCatalogChain& chain,
    std::span<const DeliverySegmentCatalogIdentity> catalogs,
    const DeliveryCatalogChainVerificationLimits& limits) noexcept {
    try {
        const auto chain_error =
            InterpretationDeliveryCatalogChainCodec::validate(
                chain, limits.chain);
        if (chain_error != DeliveryCatalogChainError::None) {
            const auto status = chain_error ==
                        DeliveryCatalogChainError::LimitExceeded
                ? Status::LimitExceeded
                : Status::ChainInvalid;
            return failure(status, std::numeric_limits<std::size_t>::max(),
                           chain_error);
        }
        if (catalogs.size() != chain.sealed_epochs.size() + 1)
            return failure(Status::CatalogCountMismatch);

        DeliveryCatalogChainVerification result;
        result.status = Status::Complete;
        std::optional<DeliverySegmentDescriptor> previous_segment;

        for (std::size_t index = 0; index < catalogs.size(); ++index) {
            const bool active = index == chain.sealed_epochs.size();
            const auto& identity = catalogs[index];
            const auto expected_first = active
                ? chain.active_first_segment_index
                : chain.sealed_epochs[index].first_segment_index;
            const auto expected_count = active
                ? chain.active_segment_count
                : chain.sealed_epochs[index].segment_count;
            const auto expected_generation = active
                ? chain.active_catalog_generation
                : chain.sealed_epochs[index].catalog_generation;
            const Digest& expected_digest = active
                ? chain.active_catalog_digest
                : chain.sealed_epochs[index].catalog_digest;

            const auto catalog_error =
                SegmentedInterpretationDelivery::validate_catalog(
                    identity.catalog, limits.catalog.delivery);
            if (catalog_error != DeliverySegmentCatalogError::None) {
                const auto status = catalog_error ==
                            DeliverySegmentCatalogError::LimitExceeded
                    ? Status::LimitExceeded
                    : Status::CatalogInvalid;
                return failure(status, index);
            }
            const auto canonical_digest =
                InterpretationDeliverySegmentCatalogCodec::artifact_digest(
                    identity.catalog, limits.catalog);
            if (!canonical_digest)
                return failure(Status::LimitExceeded, index);
            if (identity.catalog.generation != expected_generation)
                return failure(Status::CatalogGenerationMismatch, index);
            if (*canonical_digest != identity.artifact_digest ||
                identity.artifact_digest != expected_digest)
                return failure(Status::CatalogDigestMismatch, index);
            if (identity.catalog.segments.size() != expected_count ||
                identity.catalog.segments.empty() ||
                identity.catalog.segments.front().segment_index !=
                    expected_first)
                return failure(Status::CatalogRangeMismatch, index);

            if (active) {
                if (identity.catalog.segments.back().state !=
                    DeliverySegmentState::Active)
                    return failure(Status::CatalogStateMismatch, index);
            } else if (!std::all_of(
                           identity.catalog.segments.begin(),
                           identity.catalog.segments.end(),
                           [](const DeliverySegmentDescriptor& segment) {
                               return segment.state ==
                                   DeliverySegmentState::Sealed;
                           })) {
                return failure(Status::CatalogStateMismatch, index);
            }

            const auto& first = identity.catalog.segments.front();
            if (previous_segment) {
                if (first.segment_index !=
                        previous_segment->segment_index + 1 ||
                    first.previous_segment_digest !=
                        previous_segment->content_digest ||
                    !cross_catalog_sequence_continuity(
                        *previous_segment, first))
                    return failure(
                        Status::SegmentContinuityViolation, index);
            } else if (first.segment_index != 0) {
                return failure(Status::CatalogRangeMismatch, index);
            }

            for (const auto& segment : identity.catalog.segments) {
                if (!checked_add(
                        segment.committed_bytes,
                        limits.maximum_total_bytes, result.total_bytes) ||
                    !checked_add(
                        segment.record_count,
                        std::numeric_limits<std::uint64_t>::max(),
                        result.total_records) ||
                    !checked_add(
                        segment.transaction_count,
                        std::numeric_limits<std::uint64_t>::max(),
                        result.total_transactions) ||
                    result.segments_verified ==
                        std::numeric_limits<std::uint64_t>::max())
                    return failure(Status::LimitExceeded, index);
                ++result.segments_verified;
            }
            previous_segment = identity.catalog.segments.back();
            ++result.catalogs_verified;
        }
        return result;
    } catch (...) {
        return failure(Status::LimitExceeded);
    }
}

}  // namespace core::interpretation
