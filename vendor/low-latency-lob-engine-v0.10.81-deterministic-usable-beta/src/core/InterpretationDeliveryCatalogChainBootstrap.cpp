#include "core/InterpretationDeliveryCatalogChainBootstrap.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <string_view>
#include <utility>
#include <vector>

#include "core/InterpretationDeliverySegmentRotation.h"
#include "InterpretationDeliveryCatalogTransactionSupport.h"

namespace core::interpretation {
namespace {

using Status = DeliveryCatalogChainBootstrapStatus;
using detail::CatalogArtifactPreparation;
using detail::DeliveryCatalogGuardLease;

enum class FileState : std::uint8_t { Absent, Regular, Unsafe, IoError };

DeliveryCatalogChainBootstrapResult failure(Status status) noexcept {
    DeliveryCatalogChainBootstrapResult result;
    result.status = status;
    return result;
}

DeliveryCatalogChainBootstrapResult success(
    Status status, DeliveryCatalogChainAuthoritySelection selection) noexcept {
    DeliveryCatalogChainBootstrapResult result;
    result.status = status;
    result.selection = std::move(selection);
    return result;
}

FileState observe_file(const std::string& path) noexcept {
    try {
        std::error_code error;
        const auto state = std::filesystem::symlink_status(path, error);
        if (error)
            return error == std::errc::no_such_file_or_directory
                ? FileState::Absent : FileState::IoError;
        if (!std::filesystem::exists(state)) return FileState::Absent;
        return std::filesystem::is_regular_file(state)
            ? FileState::Regular : FileState::Unsafe;
    } catch (...) {
        return FileState::IoError;
    }
}

bool fresh_segment_topology_is_retryable(
    const std::string& delivery_base_path) noexcept {
    try {
        const std::filesystem::path base(delivery_base_path);
        const auto parent = base.parent_path().empty()
            ? std::filesystem::path(".") : base.parent_path();
        const std::string prefix = base.filename().string() + ".segment.";
        std::error_code error;
        std::filesystem::directory_iterator iterator(parent, error);
        if (error) return false;
        bool observed_zero = false;
        for (const auto& entry : iterator) {
            const auto name = entry.path().filename().string();
            if (!name.starts_with(prefix)) continue;
            const std::string_view suffix(
                name.data() + prefix.size(), name.size() - prefix.size());
            if (suffix != "000000000000" || observed_zero)
                return false;
            const auto state = entry.symlink_status(error);
            if (error || !std::filesystem::is_regular_file(state) ||
                entry.file_size(error) != 0 || error)
                return false;
            observed_zero = true;
        }
        return true;
    } catch (...) {
        return false;
    }
}

bool catalog_artifacts_are_retryable(
    const std::string& catalog_base_path,
    const std::string& expected_path) noexcept {
    try {
        if (observe_file(catalog_base_path) != FileState::Absent)
            return false;
        const std::filesystem::path base(catalog_base_path);
        const auto parent = base.parent_path().empty()
            ? std::filesystem::path(".") : base.parent_path();
        const std::string prefix = base.filename().string() + ".epoch.";
        const auto expected_name =
            std::filesystem::path(expected_path).filename().string();
        std::error_code error;
        std::filesystem::directory_iterator iterator(parent, error);
        if (error) return false;
        for (const auto& entry : iterator) {
            const auto name = entry.path().filename().string();
            if (!name.starts_with(prefix)) continue;
            if (name != expected_name && name != expected_name + ".tmp")
                return false;
            const auto state = entry.symlink_status(error);
            if (error || !std::filesystem::is_regular_file(state))
                return false;
        }
        return true;
    } catch (...) {
        return false;
    }
}

bool chain_residue_is_retryable(const std::string& chain_path) noexcept {
    if (observe_file(chain_path + ".bak.1") != FileState::Absent)
        return false;
    if (observe_file(chain_path + ".bak.2") != FileState::Absent)
        return false;
    const auto temporary = observe_file(chain_path + ".tmp");
    return temporary == FileState::Absent || temporary == FileState::Regular;
}

std::optional<DeliverySegmentCatalogIdentity> fresh_catalog(
    const std::string& delivery_base_path,
    const DeliveryCatalogChainVerificationLimits& limits,
    core::IPersistenceBoundaryObserver* observer,
    std::string& active_path) noexcept {
    const auto path = SegmentedInterpretationDelivery::segment_path(
        delivery_base_path, 0);
    if (!path || !detail::prepare_durable_empty_delivery_file(*path, observer))
        return std::nullopt;
    const auto inspected = SegmentedInterpretationDelivery::inspect(
        *path, 0, DeliverySegmentState::Active, {}, limits.catalog.delivery);
    if (inspected.status != SegmentedDeliveryStatus::Complete ||
        !inspected.descriptor || inspected.descriptor->record_count != 0 ||
        inspected.descriptor->committed_bytes != 0)
        return std::nullopt;
    DeliverySegmentCatalog catalog{1, {*inspected.descriptor}};
    const auto digest =
        InterpretationDeliverySegmentCatalogCodec::artifact_digest(
            catalog, limits.catalog);
    if (!digest) return std::nullopt;
    active_path = *path;
    return DeliverySegmentCatalogIdentity{std::move(catalog), *digest};
}

}  // namespace

DeliveryCatalogChainBootstrapResult
InterpretationDeliveryCatalogChainBootstrap::initialize(
    const std::string& delivery_base_path,
    const std::string& catalog_base_path,
    const std::string& chain_path,
    const std::string& legacy_catalog_path,
    std::size_t chain_retention_count,
    const DeliveryCatalogChainVerificationLimits& limits,
    core::IPersistenceBoundaryObserver* observer) noexcept {
    try {
        if (!detail::valid_transaction_path(delivery_base_path) ||
            !detail::valid_transaction_path(catalog_base_path) ||
            !detail::valid_transaction_path(chain_path) ||
            (!legacy_catalog_path.empty() &&
             !detail::valid_transaction_path(legacy_catalog_path)) ||
            chain_retention_count < 2 ||
            chain_retention_count >
                InterpretationDeliveryCatalogChainFile::maximum_retention_count)
            return failure(Status::InvalidConfiguration);

        const std::string guard_path =
            delivery_base_path +
            InterpretationDeliverySegmentRotation::guard_suffix;
        std::vector<std::string> paths{
            delivery_base_path, catalog_base_path, chain_path, guard_path};
        if (!legacy_catalog_path.empty())
            paths.push_back(legacy_catalog_path);
        if (!detail::distinct_transaction_paths(paths))
            return failure(Status::InvalidConfiguration);

        DeliveryCatalogGuardLease guard;
        if (!guard.acquire(guard_path))
            return failure(Status::OwnershipUnavailable);

        const auto chain_state = observe_file(chain_path);
        if (chain_state == FileState::Regular) {
            auto selected =
                InterpretationDeliveryCatalogChainAuthority::select_primary(
                    delivery_base_path, catalog_base_path, chain_path, limits);
            return selected
                ? success(Status::ExistingAuthority, std::move(selected))
                : failure(Status::ExistingAuthorityInvalid);
        }
        if (chain_state != FileState::Absent ||
            !chain_residue_is_retryable(chain_path))
            return failure(Status::AmbiguousArtifacts);

        DeliverySegmentCatalogIdentity catalog_identity;
        std::string expected_active_path;
        Status completed_status = Status::Initialized;
        if (legacy_catalog_path.empty()) {
            if (!fresh_segment_topology_is_retryable(delivery_base_path))
                return failure(Status::AmbiguousArtifacts);
            auto catalog = fresh_catalog(
                delivery_base_path, limits, observer, expected_active_path);
            if (!catalog) return failure(Status::SuccessorUnavailable);
            catalog_identity = std::move(*catalog);
        } else {
            auto legacy = InterpretationDeliverySegmentAuthority::select_primary(
                delivery_base_path, legacy_catalog_path, limits.catalog);
            if (!legacy)
                return failure(Status::LegacyAuthorityInvalid);
            catalog_identity = *legacy.catalog_identity;
            expected_active_path = std::move(legacy.active_path);
            completed_status = Status::Migrated;
        }

        const auto catalog_path =
            InterpretationDeliveryCatalogChainAuthority::catalog_artifact_path(
                catalog_base_path, 0, catalog_identity.catalog.generation);
        if (!catalog_path ||
            !detail::distinct_transaction_paths(
                {delivery_base_path, catalog_base_path, chain_path,
                 guard_path, expected_active_path, *catalog_path}) ||
            !catalog_artifacts_are_retryable(
                catalog_base_path, *catalog_path))
            return failure(Status::AmbiguousArtifacts);

        const auto prepared = detail::prepare_catalog_artifact(
            *catalog_path, catalog_identity, limits.catalog, observer);
        if (prepared == CatalogArtifactPreparation::Conflict)
            return failure(Status::CatalogConflict);
        if (prepared != CatalogArtifactPreparation::Ready)
            return failure(Status::CatalogPublishFailed);
        if (observer)
            observer->reached(
                core::PersistenceBoundary::DeliveryChainBootstrapCatalogPrepared);

        const auto& catalog = catalog_identity.catalog;
        if (catalog.segments.empty()) return failure(Status::ProposalInvalid);
        DeliveryCatalogChain chain{
            1,
            {},
            0,
            catalog.segments.front().segment_index,
            static_cast<std::uint64_t>(catalog.segments.size()),
            catalog.generation,
            catalog_identity.artifact_digest,
            {},
        };
        const std::array graph{catalog_identity};
        if (!InterpretationDeliveryCatalogChainVerifier::verify(
                chain, graph, limits))
            return failure(Status::ProposalInvalid);
        if (observer)
            observer->reached(
                core::PersistenceBoundary::DeliveryChainBootstrapGraphVerified);

        if (!InterpretationDeliveryCatalogChainFile::write(
                chain_path, chain, chain_retention_count, observer,
                limits.chain))
            return failure(Status::ChainPublishFailed);
        if (observer)
            observer->reached(
                core::PersistenceBoundary::DeliveryChainBootstrapChainCommitted);

        auto selected =
            InterpretationDeliveryCatalogChainAuthority::select_primary(
                delivery_base_path, catalog_base_path, chain_path, limits);
        if (!selected || selected.catalog_identities.size() != 1 ||
            selected.catalog_identities.front() != catalog_identity ||
            selected.active_segment_path != expected_active_path)
            return failure(Status::FinalAuthorityInvalid);
        if (observer)
            observer->reached(
                core::PersistenceBoundary::DeliveryChainBootstrapAuthorityVerified);
        return success(completed_status, std::move(selected));
    } catch (...) {
        return failure(Status::FinalAuthorityInvalid);
    }
}

}  // namespace core::interpretation
