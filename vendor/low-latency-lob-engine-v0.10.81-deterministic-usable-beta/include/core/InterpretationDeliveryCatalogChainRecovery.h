#ifndef CORE_INTERPRETATION_DELIVERY_CATALOG_CHAIN_RECOVERY_H
#define CORE_INTERPRETATION_DELIVERY_CATALOG_CHAIN_RECOVERY_H

#include <cstdint>
#include <optional>
#include <string>

#include "core/InterpretationDeliveryCatalogChainAuthority.h"

namespace core::interpretation {

enum class DeliveryCatalogChainRecoveryStatus : std::uint8_t {
    Selected,
    RepairedAndSelected,
    InvalidConfiguration,
    OwnershipUnavailable,
    ChainRestoreFailed,
    CatalogRestoreFailed,
    ArtifactGraphMismatch,
    SealedTopologyMismatch,
    ActiveRecoveryFailed,
    FinalVerificationFailed,
};

struct DeliveryCatalogChainRecoveryResult final {
    DeliveryCatalogChainRecoveryStatus status =
        DeliveryCatalogChainRecoveryStatus::InvalidConfiguration;
    std::optional<DeliveryCatalogChainAuthoritySelection> selection;

    [[nodiscard]] explicit operator bool() const noexcept {
        return (status == DeliveryCatalogChainRecoveryStatus::Selected ||
                status == DeliveryCatalogChainRecoveryStatus::
                    RepairedAndSelected) &&
               selection && static_cast<bool>(*selection);
    }
    [[nodiscard]] bool repaired() const noexcept {
        return status == DeliveryCatalogChainRecoveryStatus::
            RepairedAndSelected;
    }
};

// Selects the named chain under the topology lease and repairs only a scanner-
// classified incomplete transaction at the active file tail. Historical and
// sealed topology is verified before the active file is opened for recovery.
class InterpretationDeliveryCatalogChainRecovery final {
public:
    [[nodiscard]] static DeliveryCatalogChainRecoveryResult recover_primary(
        const std::string& delivery_base_path,
        const std::string& catalog_base_path,
        const std::string& chain_path,
        const DeliveryCatalogChainVerificationLimits& limits = {}) noexcept;
};

}  // namespace core::interpretation

#endif
