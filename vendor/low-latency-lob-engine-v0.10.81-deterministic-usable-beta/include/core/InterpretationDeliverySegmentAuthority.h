#ifndef CORE_INTERPRETATION_DELIVERY_SEGMENT_AUTHORITY_H
#define CORE_INTERPRETATION_DELIVERY_SEGMENT_AUTHORITY_H

#include <cstdint>
#include <optional>
#include <string>

#include "core/InterpretationDeliverySegmentCatalog.h"

namespace core::interpretation {

enum class DeliverySegmentAuthorityStatus : std::uint8_t {
    Selected,
    InvalidConfiguration,
    CatalogRestoreFailed,
    TopologyMismatch,
};

struct DeliverySegmentAuthoritySelection final {
    DeliverySegmentAuthorityStatus status =
        DeliverySegmentAuthorityStatus::InvalidConfiguration;
    std::optional<DeliverySegmentCatalogIdentity> catalog_identity;
    std::optional<DeliverySegmentDescriptor> observed_active;
    std::string active_path;

    [[nodiscard]] explicit operator bool() const noexcept {
        return status == DeliverySegmentAuthorityStatus::Selected &&
               catalog_identity && observed_active && !active_path.empty();
    }
};

// Restores only the named primary authority. Retained backups cannot be
// selected safely without a higher-level artifact binding the intended
// generation after writes may have resumed in a published successor.
class InterpretationDeliverySegmentAuthority final {
public:
    [[nodiscard]] static DeliverySegmentAuthoritySelection select_primary(
        const std::string& delivery_base_path,
        const std::string& catalog_path,
        const DeliverySegmentCatalogCodecLimits& limits = {}) noexcept;
};

}  // namespace core::interpretation

#endif
