#ifndef CORE_INTERPRETATION_DELIVERY_SEGMENT_ROTATION_H
#define CORE_INTERPRETATION_DELIVERY_SEGMENT_ROTATION_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include "core/InterpretationDeliverySegmentCatalog.h"

namespace core::interpretation {

enum class DeliverySegmentRotationStatus : std::uint8_t {
    Rotated,
    InvalidConfiguration,
    OwnershipUnavailable,
    CatalogRestoreFailed,
    TopologyMismatch,
    ActiveSegmentEmpty,
    GenerationExhausted,
    LimitExceeded,
    SuccessorUnavailable,
    CatalogPublishFailed,
    CatalogVerificationFailed,
    FinalVerificationFailed,
};

struct DeliverySegmentRotationResult final {
    DeliverySegmentRotationStatus status =
        DeliverySegmentRotationStatus::InvalidConfiguration;
    std::optional<DeliverySegmentCatalogIdentity> previous_catalog;
    std::optional<DeliverySegmentCatalogIdentity> published_catalog;
    std::string successor_path;

    [[nodiscard]] explicit operator bool() const noexcept {
        return status == DeliverySegmentRotationStatus::Rotated &&
               previous_catalog && published_catalog;
    }
};

// Offline/quiescent rotation transaction. The asynchronous delivery sink
// consumes it only after closing admission, draining its worker, and releasing
// the active writer.
class InterpretationDeliverySegmentRotation final {
public:
    static constexpr const char* guard_suffix = ".delivery-rotation.lock";

    [[nodiscard]] static DeliverySegmentRotationResult rotate(
        const std::string& delivery_base_path,
        const std::string& catalog_path,
        std::size_t retention_count = 2,
        const DeliverySegmentCatalogCodecLimits& limits = {},
        core::IPersistenceBoundaryObserver* observer = nullptr) noexcept;
};

}  // namespace core::interpretation

#endif
