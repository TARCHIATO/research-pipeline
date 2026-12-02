#ifndef CORE_INTERPRETATION_DELIVERY_CATALOG_CHAIN_AUTHORITY_H
#define CORE_INTERPRETATION_DELIVERY_CATALOG_CHAIN_AUTHORITY_H

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "core/InterpretationDeliveryCatalogChainFile.h"
#include "core/InterpretationDeliveryCatalogChainVerifier.h"
#include "core/InterpretationDeliverySegmentAuthority.h"

namespace core::interpretation {

enum class DeliveryCatalogChainAuthorityStatus : std::uint8_t {
    Selected,
    InvalidConfiguration,
    ChainRestoreFailed,
    CatalogRestoreFailed,
    ArtifactGraphMismatch,
    SealedTopologyMismatch,
    ActiveTopologyMismatch,
};

struct DeliveryCatalogChainAuthoritySelection final {
    DeliveryCatalogChainAuthorityStatus status =
        DeliveryCatalogChainAuthorityStatus::InvalidConfiguration;
    std::optional<DeliveryCatalogChainIdentity> chain_identity;
    std::vector<DeliverySegmentCatalogIdentity> catalog_identities;
    std::optional<DeliverySegmentDescriptor> observed_active;
    std::string active_catalog_path;
    std::string active_segment_path;

    [[nodiscard]] explicit operator bool() const noexcept {
        return status == DeliveryCatalogChainAuthorityStatus::Selected &&
               chain_identity && !catalog_identities.empty() &&
               observed_active && !active_catalog_path.empty() &&
               !active_segment_path.empty();
    }
};

// Selects only the explicitly named primary chain and deterministic primary
// epoch catalogs. Retained backups are evidence, never implicit authority.
class InterpretationDeliveryCatalogChainAuthority final {
public:
    static constexpr std::uint64_t maximum_epoch_index =
        UINT64_C(999999999999);

    [[nodiscard]] static std::optional<std::string> catalog_artifact_path(
        const std::string& catalog_base_path,
        std::uint64_t epoch_index,
        std::uint64_t catalog_generation);

    [[nodiscard]] static DeliveryCatalogChainAuthoritySelection select_primary(
        const std::string& delivery_base_path,
        const std::string& catalog_base_path,
        const std::string& chain_path,
        const DeliveryCatalogChainVerificationLimits& limits = {}) noexcept;
};

}  // namespace core::interpretation

#endif
