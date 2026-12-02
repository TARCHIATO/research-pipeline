#ifndef CORE_INTERPRETATION_DELIVERY_CATALOG_EPOCH_TRANSITION_H
#define CORE_INTERPRETATION_DELIVERY_CATALOG_EPOCH_TRANSITION_H

#include <cstdint>
#include <optional>
#include <vector>

#include "core/InterpretationDeliveryCatalogChainAuthority.h"

namespace core::interpretation {

enum class DeliveryCatalogEpochTransitionStatus : std::uint8_t {
    Prepared,
    InvalidAuthority,
    ActiveCatalogNotAtCapacity,
    ActiveSegmentEmpty,
    IdentifierExhausted,
    LimitExceeded,
    ProposalInvalid,
};

struct DeliveryCatalogEpochTransitionPlan final {
    DeliveryCatalogEpochTransitionStatus status =
        DeliveryCatalogEpochTransitionStatus::InvalidAuthority;
    std::optional<DeliverySegmentCatalogIdentity> sealed_catalog;
    std::optional<DeliverySegmentCatalogIdentity> next_active_catalog;
    std::optional<DeliveryCatalogChainIdentity> proposed_chain;
    std::vector<DeliverySegmentCatalogIdentity> proposed_catalog_graph;

    [[nodiscard]] explicit operator bool() const noexcept {
        return status == DeliveryCatalogEpochTransitionStatus::Prepared &&
               sealed_catalog && next_active_catalog && proposed_chain &&
               !proposed_catalog_graph.empty();
    }
};

// Pure copy-on-write transition planner. It creates no files and changes no
// selected authority; all proposed identities are canonical codec digests.
class InterpretationDeliveryCatalogEpochTransition final {
public:
    [[nodiscard]] static DeliveryCatalogEpochTransitionPlan prepare(
        const DeliveryCatalogChainAuthoritySelection& authority,
        const DeliveryCatalogChainVerificationLimits& limits = {}) noexcept;
};

}  // namespace core::interpretation

#endif
