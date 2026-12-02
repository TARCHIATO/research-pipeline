#ifndef CORE_INTERPRETATION_DELIVERY_CATALOG_EPOCH_TRANSACTION_H
#define CORE_INTERPRETATION_DELIVERY_CATALOG_EPOCH_TRANSACTION_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include "core/InterpretationDeliveryCatalogEpochTransition.h"

namespace core::interpretation {

enum class DeliveryCatalogEpochTransactionStatus : std::uint8_t {
    Transitioned,
    InvalidConfiguration,
    OwnershipUnavailable,
    AuthoritySelectionFailed,
    PlanRejected,
    SuccessorUnavailable,
    CatalogConflict,
    CatalogPublishFailed,
    PreparedGraphInvalid,
    ChainPublishFailed,
    ChainVerificationFailed,
    FinalAuthorityInvalid,
};

struct DeliveryCatalogEpochTransactionResult final {
    DeliveryCatalogEpochTransactionStatus status =
        DeliveryCatalogEpochTransactionStatus::InvalidConfiguration;
    DeliveryCatalogChainAuthorityStatus authority_status =
        DeliveryCatalogChainAuthorityStatus::InvalidConfiguration;
    DeliveryCatalogEpochTransitionStatus plan_status =
        DeliveryCatalogEpochTransitionStatus::InvalidAuthority;
    std::optional<DeliveryCatalogChainIdentity> previous_chain;
    std::optional<DeliveryCatalogChainIdentity> published_chain;
    std::optional<DeliverySegmentCatalogIdentity> sealed_catalog;
    std::optional<DeliverySegmentCatalogIdentity> next_active_catalog;
    std::string sealed_catalog_path;
    std::string next_active_catalog_path;
    std::string successor_segment_path;

    [[nodiscard]] explicit operator bool() const noexcept {
        return status == DeliveryCatalogEpochTransactionStatus::Transitioned &&
               previous_chain && published_chain && sealed_catalog &&
               next_active_catalog && !sealed_catalog_path.empty() &&
               !next_active_catalog_path.empty() &&
               !successor_segment_path.empty();
    }
};

// Exclusive offline/quiescent epoch transaction. Generation-qualified
// catalogs and the empty successor are durable before the chain is published;
// the chain rename is the sole authority-switching commit point.
class InterpretationDeliveryCatalogEpochTransaction final {
public:
    [[nodiscard]] static DeliveryCatalogEpochTransactionResult execute(
        const std::string& delivery_base_path,
        const std::string& catalog_base_path,
        const std::string& chain_path,
        std::size_t chain_retention_count = 2,
        const DeliveryCatalogChainVerificationLimits& limits = {},
        core::IPersistenceBoundaryObserver* boundary_observer = nullptr)
        noexcept;
};

}  // namespace core::interpretation

#endif
