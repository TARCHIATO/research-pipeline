#include "core/InterpretationDeliveryCatalogChainRotationTransaction.h"

#include <utility>

#include "core/InterpretationDeliverySegmentRotation.h"
#include "InterpretationDeliveryCatalogTransactionSupport.h"

namespace core::interpretation {
namespace {

using Status = DeliveryCatalogChainRotationTransactionStatus;
using detail::CatalogArtifactPreparation;
using detail::DeliveryCatalogGuardLease;

DeliveryCatalogChainRotationTransactionResult failed(
    Status status,
    DeliveryCatalogChainRotationTransactionResult result = {}) noexcept {
    result.status = status;
    return result;
}

}  // namespace

DeliveryCatalogChainRotationTransactionResult
InterpretationDeliveryCatalogChainRotationTransaction::execute(
    const std::string& delivery_base_path,
    const std::string& catalog_base_path,
    const std::string& chain_path,
    std::size_t chain_retention_count,
    const DeliveryCatalogChainVerificationLimits& limits,
    core::IPersistenceBoundaryObserver* observer) noexcept {
    DeliveryCatalogChainRotationTransactionResult result;
    try {
        if (!detail::valid_transaction_path(delivery_base_path) ||
            !detail::valid_transaction_path(catalog_base_path) ||
            !detail::valid_transaction_path(chain_path) ||
            chain_retention_count < 2 ||
            chain_retention_count >
                InterpretationDeliveryCatalogChainFile::maximum_retention_count)
            return failed(Status::InvalidConfiguration, std::move(result));

        const std::string guard_path =
            delivery_base_path +
            InterpretationDeliverySegmentRotation::guard_suffix;
        if (!detail::distinct_transaction_paths(
                {delivery_base_path, catalog_base_path,
                 chain_path, guard_path}))
            return failed(Status::InvalidConfiguration, std::move(result));

        DeliveryCatalogGuardLease guard;
        if (!guard.acquire(guard_path))
            return failed(Status::OwnershipUnavailable, std::move(result));

        auto authority =
            InterpretationDeliveryCatalogChainAuthority::select_primary(
                delivery_base_path, catalog_base_path, chain_path, limits);
        result.authority_status = authority.status;
        if (!authority)
            return failed(
                Status::AuthoritySelectionFailed, std::move(result));
        result.previous_chain = authority.chain_identity;

        auto plan = InterpretationDeliveryCatalogChainRotation::prepare(
            authority, limits);
        result.plan_status = plan.status;
        if (!plan)
            return failed(Status::PlanRejected, std::move(result));

        const auto catalog_path =
            InterpretationDeliveryCatalogChainAuthority::catalog_artifact_path(
                catalog_base_path,
                authority.chain_identity->chain.active_epoch_index,
                plan.proposed_active_catalog->catalog.generation);
        const auto successor_path =
            SegmentedInterpretationDelivery::segment_path(
                delivery_base_path,
                plan.proposed_active_catalog->catalog.segments.back()
                    .segment_index);
        if (!catalog_path || !successor_path ||
            !detail::distinct_transaction_paths(
                {delivery_base_path, catalog_base_path, chain_path,
                 guard_path, authority.active_catalog_path,
                 authority.active_segment_path, *catalog_path,
                 *successor_path}))
            return failed(Status::InvalidConfiguration, std::move(result));
        result.published_catalog_path = *catalog_path;
        result.successor_segment_path = *successor_path;

        if (!detail::prepare_durable_empty_delivery_file(
                *successor_path, observer))
            return failed(Status::SuccessorUnavailable, std::move(result));
        if (observer)
            observer->reached(
                core::PersistenceBoundary::DeliveryChainRotationSuccessorPrepared);

        const auto catalog = detail::prepare_catalog_artifact(
            *catalog_path, *plan.proposed_active_catalog,
            limits.catalog, observer);
        if (catalog == CatalogArtifactPreparation::Conflict)
            return failed(Status::CatalogConflict, std::move(result));
        if (catalog != CatalogArtifactPreparation::Ready)
            return failed(Status::CatalogPublishFailed, std::move(result));
        if (observer)
            observer->reached(
                core::PersistenceBoundary::DeliveryChainRotationCatalogPrepared);

        if (!InterpretationDeliveryCatalogChainVerifier::verify(
                plan.proposed_chain->chain,
                plan.proposed_catalog_graph, limits))
            return failed(Status::PreparedGraphInvalid, std::move(result));
        if (observer)
            observer->reached(
                core::PersistenceBoundary::DeliveryChainRotationGraphVerified);

        if (!InterpretationDeliveryCatalogChainFile::write(
                chain_path, plan.proposed_chain->chain,
                chain_retention_count, observer, limits.chain))
            return failed(Status::ChainPublishFailed, std::move(result));
        if (observer)
            observer->reached(
                core::PersistenceBoundary::DeliveryChainRotationChainCommitted);

        auto published =
            InterpretationDeliveryCatalogChainFile::restore_identity(
                chain_path, limits.chain);
        if (published != plan.proposed_chain)
            return failed(Status::ChainVerificationFailed, std::move(result));
        result.published_chain = std::move(published);

        auto selected =
            InterpretationDeliveryCatalogChainAuthority::select_primary(
                delivery_base_path, catalog_base_path, chain_path, limits);
        if (!selected || selected.chain_identity != result.published_chain ||
            selected.catalog_identities != plan.proposed_catalog_graph ||
            selected.active_catalog_path != *catalog_path ||
            selected.active_segment_path != *successor_path)
            return failed(Status::FinalAuthorityInvalid, std::move(result));
        if (observer)
            observer->reached(
                core::PersistenceBoundary::DeliveryChainRotationAuthorityVerified);

        result.published_catalog =
            std::move(plan.proposed_active_catalog);
        result.status = Status::Rotated;
        return result;
    } catch (...) {
        return failed(Status::FinalAuthorityInvalid, std::move(result));
    }
}

}  // namespace core::interpretation
