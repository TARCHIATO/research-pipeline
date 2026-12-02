#include "core/InterpretationDeliveryCatalogEpochTransaction.h"

#include <utility>

#include "core/InterpretationDeliverySegmentRotation.h"
#include "InterpretationDeliveryCatalogTransactionSupport.h"

namespace core::interpretation {
namespace {

using Status = DeliveryCatalogEpochTransactionStatus;
using detail::CatalogArtifactPreparation;
using detail::DeliveryCatalogGuardLease;
using detail::distinct_transaction_paths;
using detail::prepare_catalog_artifact;
using detail::prepare_durable_empty_delivery_file;
using detail::valid_transaction_path;

DeliveryCatalogEpochTransactionResult failed(
    Status status, DeliveryCatalogEpochTransactionResult result = {}) noexcept {
    result.status = status;
    return result;
}

}  // namespace

DeliveryCatalogEpochTransactionResult
InterpretationDeliveryCatalogEpochTransaction::execute(
    const std::string& delivery_base_path,
    const std::string& catalog_base_path,
    const std::string& chain_path,
    std::size_t chain_retention_count,
    const DeliveryCatalogChainVerificationLimits& limits,
    core::IPersistenceBoundaryObserver* observer) noexcept {
    DeliveryCatalogEpochTransactionResult result;
    try {
        if (!valid_transaction_path(delivery_base_path) ||
            !valid_transaction_path(catalog_base_path) ||
            !valid_transaction_path(chain_path) ||
            chain_retention_count < 2 ||
            chain_retention_count >
                InterpretationDeliveryCatalogChainFile::maximum_retention_count)
            return failed(Status::InvalidConfiguration, std::move(result));

        const std::string guard_path =
            delivery_base_path +
            InterpretationDeliverySegmentRotation::guard_suffix;
        if (!distinct_transaction_paths({delivery_base_path, catalog_base_path,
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

        auto plan = InterpretationDeliveryCatalogEpochTransition::prepare(
            authority, limits);
        result.plan_status = plan.status;
        if (!plan)
            return failed(Status::PlanRejected, std::move(result));

        const auto sealed_path =
            InterpretationDeliveryCatalogChainAuthority::catalog_artifact_path(
                catalog_base_path,
                authority.chain_identity->chain.active_epoch_index,
                plan.sealed_catalog->catalog.generation);
        const auto next_path =
            InterpretationDeliveryCatalogChainAuthority::catalog_artifact_path(
                catalog_base_path,
                plan.proposed_chain->chain.active_epoch_index,
                plan.next_active_catalog->catalog.generation);
        const auto successor_path =
            SegmentedInterpretationDelivery::segment_path(
                delivery_base_path,
                plan.next_active_catalog->catalog.segments.front()
                    .segment_index);
        if (!sealed_path || !next_path || !successor_path ||
            !distinct_transaction_paths(
                {delivery_base_path, catalog_base_path, chain_path,
                 guard_path, authority.active_catalog_path,
                 authority.active_segment_path, *sealed_path,
                 *next_path, *successor_path}))
            return failed(Status::InvalidConfiguration, std::move(result));
        result.sealed_catalog_path = *sealed_path;
        result.next_active_catalog_path = *next_path;
        result.successor_segment_path = *successor_path;

        if (!prepare_durable_empty_delivery_file(*successor_path, observer))
            return failed(Status::SuccessorUnavailable, std::move(result));
        if (observer)
            observer->reached(
                core::PersistenceBoundary::DeliveryEpochSuccessorPrepared);

        const auto sealed = prepare_catalog_artifact(
            *sealed_path, *plan.sealed_catalog, limits.catalog, observer);
        if (sealed == CatalogArtifactPreparation::Conflict)
            return failed(Status::CatalogConflict, std::move(result));
        if (sealed != CatalogArtifactPreparation::Ready)
            return failed(Status::CatalogPublishFailed, std::move(result));
        if (observer)
            observer->reached(
                core::PersistenceBoundary::DeliveryEpochSealedCatalogPrepared);

        const auto next = prepare_catalog_artifact(
            *next_path, *plan.next_active_catalog, limits.catalog, observer);
        if (next == CatalogArtifactPreparation::Conflict)
            return failed(Status::CatalogConflict, std::move(result));
        if (next != CatalogArtifactPreparation::Ready)
            return failed(Status::CatalogPublishFailed, std::move(result));
        if (observer)
            observer->reached(
                core::PersistenceBoundary::DeliveryEpochNextCatalogPrepared);

        auto graph = authority.catalog_identities;
        graph.back() = *plan.sealed_catalog;
        graph.push_back(*plan.next_active_catalog);
        if (!InterpretationDeliveryCatalogChainVerifier::verify(
                plan.proposed_chain->chain, graph, limits))
            return failed(Status::PreparedGraphInvalid, std::move(result));
        if (observer)
            observer->reached(
                core::PersistenceBoundary::DeliveryEpochPreparedGraphVerified);

        if (!InterpretationDeliveryCatalogChainFile::write(
                chain_path, plan.proposed_chain->chain,
                chain_retention_count, observer, limits.chain))
            return failed(Status::ChainPublishFailed, std::move(result));
        if (observer)
            observer->reached(
                core::PersistenceBoundary::DeliveryEpochChainCommitted);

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
            selected.active_catalog_path != *next_path ||
            selected.active_segment_path != *successor_path)
            return failed(Status::FinalAuthorityInvalid, std::move(result));
        if (observer)
            observer->reached(
                core::PersistenceBoundary::DeliveryEpochAuthorityVerified);

        result.sealed_catalog = std::move(plan.sealed_catalog);
        result.next_active_catalog = std::move(plan.next_active_catalog);
        result.status = Status::Transitioned;
        return result;
    } catch (...) {
        return failed(Status::FinalAuthorityInvalid, std::move(result));
    }
}

}  // namespace core::interpretation
