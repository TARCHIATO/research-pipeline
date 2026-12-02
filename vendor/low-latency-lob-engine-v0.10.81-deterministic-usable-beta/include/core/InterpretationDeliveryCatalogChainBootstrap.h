#ifndef CORE_INTERPRETATION_DELIVERY_CATALOG_CHAIN_BOOTSTRAP_H
#define CORE_INTERPRETATION_DELIVERY_CATALOG_CHAIN_BOOTSTRAP_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include "core/InterpretationDeliveryCatalogChainAuthority.h"

namespace core::interpretation {

enum class DeliveryCatalogChainBootstrapStatus : std::uint8_t {
    Initialized,
    Migrated,
    ExistingAuthority,
    InvalidConfiguration,
    OwnershipUnavailable,
    ExistingAuthorityInvalid,
    LegacyAuthorityInvalid,
    AmbiguousArtifacts,
    SuccessorUnavailable,
    CatalogConflict,
    CatalogPublishFailed,
    ProposalInvalid,
    ChainPublishFailed,
    FinalAuthorityInvalid,
};

struct DeliveryCatalogChainBootstrapResult final {
    DeliveryCatalogChainBootstrapStatus status =
        DeliveryCatalogChainBootstrapStatus::InvalidConfiguration;
    std::optional<DeliveryCatalogChainAuthoritySelection> selection;

    [[nodiscard]] explicit operator bool() const noexcept {
        return (status == DeliveryCatalogChainBootstrapStatus::Initialized ||
                status == DeliveryCatalogChainBootstrapStatus::Migrated ||
                status ==
                    DeliveryCatalogChainBootstrapStatus::ExistingAuthority) &&
               selection && static_cast<bool>(*selection);
    }
};

// Establishes the first chained authority or selects an existing one. A
// non-empty legacy path requests an offline copy-on-write migration from that
// distinct standalone primary; the legacy artifact is never rewritten.
class InterpretationDeliveryCatalogChainBootstrap final {
public:
    [[nodiscard]] static DeliveryCatalogChainBootstrapResult initialize(
        const std::string& delivery_base_path,
        const std::string& catalog_base_path,
        const std::string& chain_path,
        const std::string& legacy_catalog_path = {},
        std::size_t chain_retention_count = 2,
        const DeliveryCatalogChainVerificationLimits& limits = {},
        core::IPersistenceBoundaryObserver* boundary_observer = nullptr)
        noexcept;
};

}  // namespace core::interpretation

#endif
