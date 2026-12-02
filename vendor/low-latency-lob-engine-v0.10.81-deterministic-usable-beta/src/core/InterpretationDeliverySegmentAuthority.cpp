#include "core/InterpretationDeliverySegmentAuthority.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <optional>
#include <utility>

namespace core::interpretation {
namespace {

bool valid_path(const std::string& path) noexcept {
    return !path.empty() && path.find('\0') == std::string::npos;
}

std::optional<std::filesystem::path> normalized_path(
    const std::string& path) noexcept {
    try {
        std::error_code error;
        auto result = std::filesystem::weakly_canonical(path, error);
        if (error) {
            error.clear();
            result = std::filesystem::absolute(path, error).lexically_normal();
        }
        if (error || result.empty()) return std::nullopt;
        return result;
    } catch (...) {
        return std::nullopt;
    }
}

std::optional<lob::utils::Sha256::Digest> digest_prefix(
    const std::string& path, std::uint64_t bytes) noexcept {
    try {
        std::ifstream input(path, std::ios::binary);
        if (!input) return std::nullopt;
        lob::utils::Sha256 digest;
        std::array<char, 64 * 1024> buffer{};
        std::uint64_t remaining = bytes;
        while (remaining != 0) {
            const auto requested = static_cast<std::streamsize>(
                std::min<std::uint64_t>(remaining, buffer.size()));
            input.read(buffer.data(), requested);
            const auto count = input.gcount();
            if (count <= 0 || count != requested) return std::nullopt;
            digest.update(buffer.data(), static_cast<std::size_t>(count));
            remaining -= static_cast<std::uint64_t>(count);
        }
        return digest.finish();
    } catch (...) {
        return std::nullopt;
    }
}

std::optional<DeliverySegmentDescriptor> inspect_topology(
    const std::string& base_path, const DeliverySegmentCatalog& catalog,
    const SegmentedDeliveryLimits& limits) noexcept {
    try {
        if (catalog.segments.empty()) return std::nullopt;
        for (std::size_t index = 0; index + 1 < catalog.segments.size();
             ++index) {
            const auto& expected = catalog.segments[index];
            const auto path = SegmentedInterpretationDelivery::segment_path(
                base_path, expected.segment_index);
            if (!path) return std::nullopt;
            const auto inspected = SegmentedInterpretationDelivery::inspect(
                *path, expected.segment_index, expected.state,
                expected.previous_segment_digest, limits);
            if (inspected.status != SegmentedDeliveryStatus::Complete ||
                !inspected.descriptor ||
                *inspected.descriptor != expected)
                return std::nullopt;
        }

        const auto& expected = catalog.segments.back();
        if (expected.state != DeliverySegmentState::Active)
            return std::nullopt;
        const auto path = SegmentedInterpretationDelivery::segment_path(
            base_path, expected.segment_index);
        if (!path) return std::nullopt;
        const auto inspected = SegmentedInterpretationDelivery::inspect(
            *path, expected.segment_index, DeliverySegmentState::Active,
            expected.previous_segment_digest, limits);
        if (inspected.status != SegmentedDeliveryStatus::Complete ||
            !inspected.descriptor)
            return std::nullopt;
        const auto& observed = *inspected.descriptor;
        if (observed == expected) return observed;
        const auto prefix = digest_prefix(*path, expected.committed_bytes);
        if (observed.committed_bytes < expected.committed_bytes ||
            observed.record_count < expected.record_count ||
            observed.transaction_count < expected.transaction_count ||
            observed.previous_segment_digest !=
                expected.previous_segment_digest ||
            !prefix || *prefix != expected.content_digest)
            return std::nullopt;
        if (expected.record_count != 0 &&
            (observed.first_source != expected.first_source ||
             observed.first_kinetic_sequence !=
                 expected.first_kinetic_sequence ||
             observed.starts_with_snapshot != expected.starts_with_snapshot))
            return std::nullopt;
        return observed;
    } catch (...) {
        return std::nullopt;
    }
}

DeliverySegmentAuthoritySelection failure(
    DeliverySegmentAuthorityStatus status,
    std::optional<DeliverySegmentCatalogIdentity> identity = std::nullopt,
    std::string active_path = {}) noexcept {
    DeliverySegmentAuthoritySelection result;
    result.status = status;
    result.catalog_identity = std::move(identity);
    result.active_path = std::move(active_path);
    return result;
}

}  // namespace

DeliverySegmentAuthoritySelection
InterpretationDeliverySegmentAuthority::select_primary(
    const std::string& delivery_base_path,
    const std::string& catalog_path,
    const DeliverySegmentCatalogCodecLimits& limits) noexcept {
    try {
        if (!valid_path(delivery_base_path) || !valid_path(catalog_path) ||
            limits.delivery.maximum_segments == 0)
            return failure(
                DeliverySegmentAuthorityStatus::InvalidConfiguration);
        const auto normalized_base = normalized_path(delivery_base_path);
        const auto normalized_catalog = normalized_path(catalog_path);
        if (!normalized_base || !normalized_catalog ||
            *normalized_base == *normalized_catalog)
            return failure(
                DeliverySegmentAuthorityStatus::InvalidConfiguration);

        auto identity =
            InterpretationDeliverySegmentCatalogFile::restore_identity(
                catalog_path, limits);
        if (!identity)
            return failure(
                DeliverySegmentAuthorityStatus::CatalogRestoreFailed);
        if (identity->catalog.segments.empty())
            return failure(DeliverySegmentAuthorityStatus::TopologyMismatch,
                           std::move(identity));
        const auto active_path =
            SegmentedInterpretationDelivery::segment_path(
                delivery_base_path,
                identity->catalog.segments.back().segment_index);
        if (!active_path)
            return failure(DeliverySegmentAuthorityStatus::TopologyMismatch,
                           std::move(identity));
        auto observed = inspect_topology(
            delivery_base_path, identity->catalog, limits.delivery);
        if (!observed)
            return failure(DeliverySegmentAuthorityStatus::TopologyMismatch,
                           std::move(identity), *active_path);

        DeliverySegmentAuthoritySelection result;
        result.status = DeliverySegmentAuthorityStatus::Selected;
        result.catalog_identity = std::move(identity);
        result.observed_active = std::move(observed);
        result.active_path = *active_path;
        return result;
    } catch (...) {
        return failure(DeliverySegmentAuthorityStatus::TopologyMismatch);
    }
}

}  // namespace core::interpretation
