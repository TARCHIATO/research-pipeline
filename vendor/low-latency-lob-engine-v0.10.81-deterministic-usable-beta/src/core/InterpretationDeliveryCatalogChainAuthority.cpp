#include "core/InterpretationDeliveryCatalogChainAuthority.h"

#include <iomanip>
#include <sstream>
#include <utility>

namespace core::interpretation {
namespace {

using Status = DeliveryCatalogChainAuthorityStatus;

bool valid_path(const std::string& path) noexcept {
    return !path.empty() && path.find('\0') == std::string::npos;
}

DeliveryCatalogChainAuthoritySelection failure(
    Status status,
    std::optional<DeliveryCatalogChainIdentity> chain_identity = std::nullopt,
    std::vector<DeliverySegmentCatalogIdentity> catalogs = {}) noexcept {
    DeliveryCatalogChainAuthoritySelection result;
    result.status = status;
    result.chain_identity = std::move(chain_identity);
    result.catalog_identities = std::move(catalogs);
    return result;
}

}  // namespace

std::optional<std::string>
InterpretationDeliveryCatalogChainAuthority::catalog_artifact_path(
    const std::string& catalog_base_path,
    std::uint64_t epoch_index,
    std::uint64_t catalog_generation) {
    if (!valid_path(catalog_base_path) ||
        epoch_index > maximum_epoch_index || catalog_generation == 0)
        return std::nullopt;
    std::ostringstream path;
    path << catalog_base_path << ".epoch." << std::setfill('0')
         << std::setw(12) << epoch_index << ".generation."
         << std::setw(20) << catalog_generation;
    return path.str();
}

DeliveryCatalogChainAuthoritySelection
InterpretationDeliveryCatalogChainAuthority::select_primary(
    const std::string& delivery_base_path,
    const std::string& catalog_base_path,
    const std::string& chain_path,
    const DeliveryCatalogChainVerificationLimits& limits) noexcept {
    try {
        if (!valid_path(delivery_base_path) ||
            !valid_path(catalog_base_path) || !valid_path(chain_path) ||
            delivery_base_path == catalog_base_path ||
            delivery_base_path == chain_path ||
            catalog_base_path == chain_path)
            return failure(Status::InvalidConfiguration);

        auto chain_identity =
            InterpretationDeliveryCatalogChainFile::restore_identity(
                chain_path, limits.chain);
        if (!chain_identity)
            return failure(Status::ChainRestoreFailed);
        const auto count =
            chain_identity->chain.sealed_epochs.size() + 1;
        std::vector<DeliverySegmentCatalogIdentity> catalogs;
        catalogs.reserve(count);
        std::vector<std::string> catalog_paths;
        catalog_paths.reserve(count);
        for (std::size_t index = 0; index < count; ++index) {
            const auto generation = index ==
                    chain_identity->chain.sealed_epochs.size()
                ? chain_identity->chain.active_catalog_generation
                : chain_identity->chain.sealed_epochs[index]
                      .catalog_generation;
            const auto path = catalog_artifact_path(
                catalog_base_path, static_cast<std::uint64_t>(index),
                generation);
            if (!path)
                return failure(
                    Status::InvalidConfiguration,
                    std::move(chain_identity), std::move(catalogs));
            auto identity =
                InterpretationDeliverySegmentCatalogFile::restore_identity(
                    *path, limits.catalog);
            if (!identity)
                return failure(
                    Status::CatalogRestoreFailed,
                    std::move(chain_identity), std::move(catalogs));
            catalog_paths.push_back(*path);
            catalogs.push_back(std::move(*identity));
        }

        const auto graph =
            InterpretationDeliveryCatalogChainVerifier::verify(
                chain_identity->chain, catalogs, limits);
        if (!graph)
            return failure(
                Status::ArtifactGraphMismatch,
                std::move(chain_identity), std::move(catalogs));

        for (std::size_t index = 0; index + 1 < catalogs.size(); ++index) {
            const auto verified = SegmentedInterpretationDelivery::verify(
                delivery_base_path, catalogs[index].catalog,
                limits.catalog.delivery);
            if (verified.status != SegmentedDeliveryStatus::Complete)
                return failure(
                    Status::SealedTopologyMismatch,
                    std::move(chain_identity), std::move(catalogs));
        }

        auto active = InterpretationDeliverySegmentAuthority::select_primary(
            delivery_base_path, catalog_paths.back(), limits.catalog);
        if (!active ||
            active.catalog_identity != catalogs.back())
            return failure(
                Status::ActiveTopologyMismatch,
                std::move(chain_identity), std::move(catalogs));

        DeliveryCatalogChainAuthoritySelection result;
        result.status = Status::Selected;
        result.chain_identity = std::move(chain_identity);
        result.catalog_identities = std::move(catalogs);
        result.observed_active = std::move(active.observed_active);
        result.active_catalog_path = std::move(catalog_paths.back());
        result.active_segment_path = std::move(active.active_path);
        return result;
    } catch (...) {
        return failure(Status::ArtifactGraphMismatch);
    }
}

}  // namespace core::interpretation
