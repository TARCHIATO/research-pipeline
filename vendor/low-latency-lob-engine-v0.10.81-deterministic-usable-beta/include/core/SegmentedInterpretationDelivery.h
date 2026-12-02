#ifndef CORE_SEGMENTED_INTERPRETATION_DELIVERY_H
#define CORE_SEGMENTED_INTERPRETATION_DELIVERY_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "core/InterpretationDeliveryFile.h"
#include "utils/Sha256.h"

namespace core::interpretation {

enum class DeliverySegmentState : std::uint8_t { Sealed = 1, Active = 2 };

struct DeliverySegmentDescriptor final {
    std::uint64_t segment_index = 0;
    DeliverySegmentState state = DeliverySegmentState::Active;
    std::uint64_t committed_bytes = 0;
    std::uint64_t record_count = 0;
    std::uint64_t transaction_count = 0;
    std::optional<lob::domain::SourceIdentity> first_source;
    std::optional<lob::domain::SourceIdentity> last_source;
    std::optional<std::uint64_t> first_kinetic_sequence;
    std::optional<std::uint64_t> last_kinetic_sequence;
    bool starts_with_snapshot = false;
    lob::utils::Sha256::Digest content_digest{};
    lob::utils::Sha256::Digest previous_segment_digest{};

    [[nodiscard]] friend bool operator==(
        const DeliverySegmentDescriptor&,
        const DeliverySegmentDescriptor&) = default;
};

struct DeliverySegmentCatalog final {
    std::uint64_t generation = 0;
    std::vector<DeliverySegmentDescriptor> segments;

    [[nodiscard]] friend bool operator==(
        const DeliverySegmentCatalog&, const DeliverySegmentCatalog&) = default;
};

struct SegmentedDeliveryLimits final {
    std::size_t maximum_segments = 4096;
    std::uint64_t maximum_total_bytes = UINT64_C(1) << 40;
    std::uint64_t maximum_segment_bytes = UINT64_C(64) << 30;
    DeliveryFileLimits file{};
};

enum class DeliverySegmentCatalogError : std::uint8_t {
    None,
    InvalidStructure,
    LimitExceeded,
    ContinuityViolation,
};

enum class SegmentedDeliveryStatus : std::uint8_t {
    Complete,
    InvalidPath,
    MissingSegment,
    IoError,
    SegmentInvalid,
    CatalogInvalid,
    DescriptorMismatch,
    LimitExceeded,
};

struct DeliverySegmentInspection final {
    SegmentedDeliveryStatus status = SegmentedDeliveryStatus::IoError;
    DeliveryFileScanStatus scan_status = DeliveryFileScanStatus::IoError;
    std::optional<DeliverySegmentDescriptor> descriptor;
};

struct SegmentedDeliveryVerification final {
    SegmentedDeliveryStatus status = SegmentedDeliveryStatus::IoError;
    DeliverySegmentCatalogError catalog_error =
        DeliverySegmentCatalogError::None;
    std::size_t segments_verified = 0;
    std::uint64_t total_bytes = 0;
    std::uint64_t total_records = 0;
    std::uint64_t total_transactions = 0;
    std::optional<lob::domain::SourceIdentity> last_source;
    std::optional<std::uint64_t> last_kinetic_sequence;
};

class SegmentedInterpretationDelivery final {
public:
    static constexpr std::uint64_t maximum_segment_index =
        UINT64_C(999999999999);

    [[nodiscard]] static std::optional<std::string> segment_path(
        const std::string& base_path, std::uint64_t segment_index);
    [[nodiscard]] static DeliverySegmentInspection inspect(
        const std::string& path, std::uint64_t segment_index,
        DeliverySegmentState state,
        const lob::utils::Sha256::Digest& previous_segment_digest = {},
        const SegmentedDeliveryLimits& limits = {});
    [[nodiscard]] static DeliverySegmentCatalogError validate_catalog(
        const DeliverySegmentCatalog& catalog,
        const SegmentedDeliveryLimits& limits = {}) noexcept;
    [[nodiscard]] static SegmentedDeliveryVerification verify(
        const std::string& base_path,
        const DeliverySegmentCatalog& catalog,
        const SegmentedDeliveryLimits& limits = {});
};

}  // namespace core::interpretation

#endif
