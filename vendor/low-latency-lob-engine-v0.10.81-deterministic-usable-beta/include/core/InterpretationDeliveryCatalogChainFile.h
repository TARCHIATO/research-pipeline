#ifndef CORE_INTERPRETATION_DELIVERY_CATALOG_CHAIN_FILE_H
#define CORE_INTERPRETATION_DELIVERY_CATALOG_CHAIN_FILE_H

#include <cstddef>
#include <optional>
#include <string>

#include "core/InterpretationDeliveryCatalogChain.h"
#include "core/PersistenceBoundaryObserver.h"

namespace core::interpretation {

struct DeliveryCatalogChainIdentity final {
    DeliveryCatalogChain chain;
    lob::utils::Sha256::Digest artifact_digest{};

    [[nodiscard]] friend bool operator==(
        const DeliveryCatalogChainIdentity&,
        const DeliveryCatalogChainIdentity&) = default;
};

// Crash-safe retained-file publisher for the chain manifest. Runtime
// authority selection and epoch transitions remain separate operations.
class InterpretationDeliveryCatalogChainFile final {
public:
    static constexpr std::size_t maximum_retention_count = 64;

    [[nodiscard]] static bool write(
        const std::string& path, const DeliveryCatalogChain& chain,
        std::size_t retention_count = 2,
        core::IPersistenceBoundaryObserver* boundary_observer = nullptr,
        const DeliveryCatalogChainLimits& limits = {});

    [[nodiscard]] static std::optional<DeliveryCatalogChain> restore(
        const std::string& path,
        const DeliveryCatalogChainLimits& limits = {});

    [[nodiscard]] static std::optional<DeliveryCatalogChainIdentity>
    restore_identity(
        const std::string& path,
        const DeliveryCatalogChainLimits& limits = {});
};

}  // namespace core::interpretation

#endif
