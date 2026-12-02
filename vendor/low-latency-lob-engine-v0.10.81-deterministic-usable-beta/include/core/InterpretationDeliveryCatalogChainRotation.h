#ifndef CORE_INTERPRETATION_DELIVERY_CATALOG_CHAIN_ROTATION_H
#define CORE_INTERPRETATION_DELIVERY_CATALOG_CHAIN_ROTATION_H

#include <cstdint>
#include <optional>
#include <vector>

#include "core/InterpretationDeliveryCatalogChainAuthority.h"

namespace core::interpretation {

enum class DeliveryCatalogChainRotationStatus : std::uint8_t {
    Prepared,
    InvalidAuthority,
    ActiveCatalogAtCapacity,
    ActiveSegmentEmpty,
    IdentifierExhausted,
    LimitExceeded,
    ProposalInvalid,
};

struct DeliveryCatalogChainRotationPlan final {
    DeliveryCatalogChainRotationStatus status =
        DeliveryCatalogChainRotationStatus::InvalidAuthority;
    std::optional<DeliverySegmentCatalogIdentity> proposed_active_catalog;
    std::optional<DeliveryCatalogChainIdentity> proposed_chain;
    std::vector<DeliverySegmentCatalogIdentity> proposed_catalog_graph;

    [[nodiscard]] explicit operator bool() const noexcept {
        return status == DeliveryCatalogChainRotationStatus::Prepared &&
               proposed_active_catalog && proposed_chain &&
               !proposed_catalog_graph.empty();
    }
};

// Pure copy-on-write planner for a normal segment rotation inside the current
// active epoch. It performs no filesystem I/O and changes no authority.
class InterpretationDeliveryCatalogChainRotation final {
public:
    [[nodiscard]] static DeliveryCatalogChainRotationPlan prepare(
        const DeliveryCatalogChainAuthoritySelection& authority,
        const DeliveryCatalogChainVerificationLimits& limits = {}) noexcept;
};

}  // namespace core::interpretation

#endif
