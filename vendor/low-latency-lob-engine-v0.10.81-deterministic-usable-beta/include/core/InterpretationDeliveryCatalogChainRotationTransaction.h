#ifndef CORE_INTERPRETATION_DELIVERY_CATALOG_CHAIN_ROTATION_TRANSACTION_H
#define CORE_INTERPRETATION_DELIVERY_CATALOG_CHAIN_ROTATION_TRANSACTION_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include "core/InterpretationDeliveryCatalogChainRotation.h"

namespace core::interpretation {

enum class DeliveryCatalogChainRotationTransactionStatus : std::uint8_t {
    Rotated,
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

struct DeliveryCatalogChainRotationTransactionResult final {
    DeliveryCatalogChainRotationTransactionStatus status =
        DeliveryCatalogChainRotationTransactionStatus::InvalidConfiguration;
    DeliveryCatalogChainAuthorityStatus authority_status =
        DeliveryCatalogChainAuthorityStatus::InvalidConfiguration;
    DeliveryCatalogChainRotationStatus plan_status =
        DeliveryCatalogChainRotationStatus::InvalidAuthority;
    std::optional<DeliveryCatalogChainIdentity> previous_chain;
    std::optional<DeliveryCatalogChainIdentity> published_chain;
    std::optional<DeliverySegmentCatalogIdentity> published_catalog;
    std::string published_catalog_path;
    std::string successor_segment_path;

    [[nodiscard]] explicit operator bool() const noexcept {
        return status ==
                   DeliveryCatalogChainRotationTransactionStatus::Rotated &&
               previous_chain && published_chain && published_catalog &&
               !published_catalog_path.empty() &&
               !successor_segment_path.empty();
    }
};

// Exclusive offline/quiescent within-epoch rotation. The successor and new
// active catalog generation are durable before the chain commit point.
class InterpretationDeliveryCatalogChainRotationTransaction final {
public:
    [[nodiscard]] static
    DeliveryCatalogChainRotationTransactionResult execute(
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
