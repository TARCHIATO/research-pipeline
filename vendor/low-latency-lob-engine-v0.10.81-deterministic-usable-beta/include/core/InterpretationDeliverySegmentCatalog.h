#ifndef CORE_INTERPRETATION_DELIVERY_SEGMENT_CATALOG_H
#define CORE_INTERPRETATION_DELIVERY_SEGMENT_CATALOG_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "core/PersistenceBoundaryObserver.h"
#include "core/SegmentedInterpretationDelivery.h"

namespace core::interpretation {

struct DeliverySegmentCatalogCodecLimits final {
    SegmentedDeliveryLimits delivery{};
    std::uint64_t maximum_catalog_bytes = UINT64_C(1) << 20;
};

enum class DeliverySegmentCatalogDecodeError : std::uint8_t {
    None,
    Truncated,
    UnsupportedFormat,
    InvalidStructure,
    LimitExceeded,
    DigestMismatch,
    ContinuityViolation,
    TrailingBytes,
};

struct DeliverySegmentCatalogDecodeResult final {
    std::optional<DeliverySegmentCatalog> catalog;
    DeliverySegmentCatalogDecodeError error =
        DeliverySegmentCatalogDecodeError::None;

    [[nodiscard]] explicit operator bool() const noexcept {
        return catalog.has_value();
    }
};

struct DeliverySegmentCatalogIdentity final {
    DeliverySegmentCatalog catalog;
    lob::utils::Sha256::Digest artifact_digest{};

    [[nodiscard]] friend bool operator==(
        const DeliverySegmentCatalogIdentity&,
        const DeliverySegmentCatalogIdentity&) = default;
};

// Portable, self-digested catalog artifact. File publication and runtime
// authority selection are deliberately separate from this pure codec.
class InterpretationDeliverySegmentCatalogCodec final {
public:
    static constexpr std::uint32_t format_version = 1;
    static constexpr std::size_t header_size = 48;
    static constexpr std::size_t descriptor_size = 160;
    static constexpr std::size_t footer_size = 32;

    [[nodiscard]] static std::size_t maximum_segment_count(
        const DeliverySegmentCatalogCodecLimits& limits = {}) noexcept;

    [[nodiscard]] static std::optional<std::vector<std::uint8_t>> encode(
        const DeliverySegmentCatalog& catalog,
        const DeliverySegmentCatalogCodecLimits& limits = {});

    [[nodiscard]] static DeliverySegmentCatalogDecodeResult decode(
        std::span<const std::uint8_t> bytes,
        const DeliverySegmentCatalogCodecLimits& limits = {}) noexcept;

    [[nodiscard]] static std::optional<lob::utils::Sha256::Digest>
    artifact_digest(
        const DeliverySegmentCatalog& catalog,
        const DeliverySegmentCatalogCodecLimits& limits = {});
};

// Crash-safe retained-file publisher for the catalog artifact. Bootstrap and
// quiescent asynchronous rotation consume this boundary; runtime configuration
// remains a separate activation decision.
class InterpretationDeliverySegmentCatalogFile final {
public:
    static constexpr std::size_t maximum_retention_count = 64;

    [[nodiscard]] static bool write(
        const std::string& path, const DeliverySegmentCatalog& catalog,
        std::size_t retention_count = 2,
        core::IPersistenceBoundaryObserver* boundary_observer = nullptr,
        const DeliverySegmentCatalogCodecLimits& limits = {});

    [[nodiscard]] static std::optional<DeliverySegmentCatalog> restore(
        const std::string& path,
        const DeliverySegmentCatalogCodecLimits& limits = {});

    [[nodiscard]] static std::optional<DeliverySegmentCatalogIdentity>
    restore_identity(
        const std::string& path,
        const DeliverySegmentCatalogCodecLimits& limits = {});
};

}  // namespace core::interpretation

#endif
