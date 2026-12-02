#include "core/InterpretationDeliveryCatalogChainRecovery.h"

#include <utility>

#include "core/InterpretationDeliveryFile.h"
#include "core/InterpretationDeliverySegmentRotation.h"
#include "InterpretationDeliveryCatalogTransactionSupport.h"

namespace core::interpretation {
namespace {

using Status = DeliveryCatalogChainRecoveryStatus;

DeliveryCatalogChainRecoveryResult failure(Status status) noexcept {
    DeliveryCatalogChainRecoveryResult result;
    result.status = status;
    return result;
}

DeliveryCatalogChainRecoveryResult success(
    Status status, DeliveryCatalogChainAuthoritySelection selection) noexcept {
    DeliveryCatalogChainRecoveryResult result;
    result.status = status;
    result.selection = std::move(selection);
    return result;
}

Status map_authority_failure(
    DeliveryCatalogChainAuthorityStatus status) noexcept {
    switch (status) {
    case DeliveryCatalogChainAuthorityStatus::InvalidConfiguration:
        return Status::InvalidConfiguration;
    case DeliveryCatalogChainAuthorityStatus::ChainRestoreFailed:
        return Status::ChainRestoreFailed;
    case DeliveryCatalogChainAuthorityStatus::CatalogRestoreFailed:
        return Status::CatalogRestoreFailed;
    case DeliveryCatalogChainAuthorityStatus::ArtifactGraphMismatch:
        return Status::ArtifactGraphMismatch;
    case DeliveryCatalogChainAuthorityStatus::SealedTopologyMismatch:
        return Status::SealedTopologyMismatch;
    case DeliveryCatalogChainAuthorityStatus::ActiveTopologyMismatch:
        return Status::ActiveRecoveryFailed;
    case DeliveryCatalogChainAuthorityStatus::Selected:
        break;
    }
    return Status::FinalVerificationFailed;
}

bool sealed_active_catalog_topology_matches(
    const std::string& delivery_base_path,
    const DeliverySegmentCatalog& catalog,
    const SegmentedDeliveryLimits& limits) noexcept {
    try {
        if (catalog.segments.empty() ||
            catalog.segments.back().state != DeliverySegmentState::Active)
            return false;
        for (std::size_t index = 0; index + 1 < catalog.segments.size();
             ++index) {
            const auto& expected = catalog.segments[index];
            if (expected.state != DeliverySegmentState::Sealed) return false;
            const auto path = SegmentedInterpretationDelivery::segment_path(
                delivery_base_path, expected.segment_index);
            if (!path) return false;
            const auto inspected = SegmentedInterpretationDelivery::inspect(
                *path, expected.segment_index, expected.state,
                expected.previous_segment_digest, limits);
            if (inspected.status != SegmentedDeliveryStatus::Complete ||
                !inspected.descriptor || *inspected.descriptor != expected)
                return false;
        }
        return true;
    } catch (...) {
        return false;
    }
}

}  // namespace

DeliveryCatalogChainRecoveryResult
InterpretationDeliveryCatalogChainRecovery::recover_primary(
    const std::string& delivery_base_path,
    const std::string& catalog_base_path,
    const std::string& chain_path,
    const DeliveryCatalogChainVerificationLimits& limits) noexcept {
    try {
        if (!detail::valid_transaction_path(delivery_base_path) ||
            !detail::valid_transaction_path(catalog_base_path) ||
            !detail::valid_transaction_path(chain_path) ||
            !detail::distinct_transaction_paths(
                {delivery_base_path, catalog_base_path, chain_path}))
            return failure(Status::InvalidConfiguration);

        const std::string guard_path =
            delivery_base_path +
            InterpretationDeliverySegmentRotation::guard_suffix;
        if (!detail::distinct_transaction_paths(
                {delivery_base_path, catalog_base_path, chain_path,
                 guard_path}))
            return failure(Status::InvalidConfiguration);

        detail::DeliveryCatalogGuardLease guard;
        if (!guard.acquire(guard_path))
            return failure(Status::OwnershipUnavailable);

        auto initial =
            InterpretationDeliveryCatalogChainAuthority::select_primary(
                delivery_base_path, catalog_base_path, chain_path, limits);
        const bool initially_selected = static_cast<bool>(initial);
        if ((!initially_selected && initial.status !=
                 DeliveryCatalogChainAuthorityStatus::ActiveTopologyMismatch) ||
            !initial.chain_identity || initial.catalog_identities.empty())
            return failure(map_authority_failure(initial.status));

        const auto& active_catalog = initial.catalog_identities.back().catalog;
        if (!initially_selected && !sealed_active_catalog_topology_matches(
                delivery_base_path, active_catalog,
                limits.catalog.delivery))
            return failure(Status::SealedTopologyMismatch);
        const auto active_path =
            SegmentedInterpretationDelivery::segment_path(
                delivery_base_path,
                active_catalog.segments.back().segment_index);
        if (!active_path)
            return failure(Status::ActiveRecoveryFailed);
        if (initially_selected && initial.active_segment_path != *active_path)
            return failure(Status::FinalVerificationFailed);

        bool repaired = false;
        {
            InterpretationDeliveryFileWriter writer(
                *active_path, limits.catalog.delivery.file,
                DeliveryFileSyncMode::Full, true, nullptr, false);
            if (!writer.is_open())
                return failure(Status::ActiveRecoveryFailed);
            repaired = writer.recovered_incomplete_tail();
        }

        auto selected =
            InterpretationDeliveryCatalogChainAuthority::select_primary(
                delivery_base_path, catalog_base_path, chain_path, limits);
        if (!selected ||
            selected.chain_identity != initial.chain_identity ||
            selected.catalog_identities != initial.catalog_identities ||
            selected.active_segment_path != *active_path)
            return failure(Status::FinalVerificationFailed);
        return success(
            repaired ? Status::RepairedAndSelected : Status::Selected,
            std::move(selected));
    } catch (...) {
        return failure(Status::FinalVerificationFailed);
    }
}

}  // namespace core::interpretation
