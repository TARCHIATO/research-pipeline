#ifndef CORE_INTERPRETATION_DELIVERY_SEGMENT_RECOVERY_H
#define CORE_INTERPRETATION_DELIVERY_SEGMENT_RECOVERY_H

#include <cstdint>
#include <optional>
#include <string>

#include "core/InterpretationDeliverySegmentAuthority.h"

namespace core::interpretation {

enum class DeliverySegmentRecoveryStatus : std::uint8_t {
    Selected,
    RepairedAndSelected,
    InvalidConfiguration,
    OwnershipUnavailable,
    CatalogRestoreFailed,
    SealedTopologyMismatch,
    ActiveRecoveryFailed,
    FinalVerificationFailed,
};

struct DeliverySegmentRecoveryResult final {
    DeliverySegmentRecoveryStatus status =
        DeliverySegmentRecoveryStatus::InvalidConfiguration;
    std::optional<DeliverySegmentAuthoritySelection> selection;

    [[nodiscard]] explicit operator bool() const noexcept {
        return (status == DeliverySegmentRecoveryStatus::Selected ||
                status ==
                    DeliverySegmentRecoveryStatus::RepairedAndSelected) &&
               selection && static_cast<bool>(*selection);
    }

    [[nodiscard]] bool repaired() const noexcept {
        return status ==
            DeliverySegmentRecoveryStatus::RepairedAndSelected;
    }
};

// Exclusive restart boundary for an existing primary authority. It validates
// sealed history, repairs only a scanner-classified incomplete active tail,
// then delegates final append-only verification to the read-only selector.
class InterpretationDeliverySegmentRecovery final {
public:
    [[nodiscard]] static DeliverySegmentRecoveryResult recover_primary(
        const std::string& delivery_base_path,
        const std::string& catalog_path,
        const DeliverySegmentCatalogCodecLimits& limits = {}) noexcept;
};

}  // namespace core::interpretation

#endif
