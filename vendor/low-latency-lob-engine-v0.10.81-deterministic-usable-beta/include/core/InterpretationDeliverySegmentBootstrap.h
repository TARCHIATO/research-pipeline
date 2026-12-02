#ifndef CORE_INTERPRETATION_DELIVERY_SEGMENT_BOOTSTRAP_H
#define CORE_INTERPRETATION_DELIVERY_SEGMENT_BOOTSTRAP_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include "core/InterpretationDeliverySegmentCatalog.h"

namespace core::interpretation {

enum class DeliverySegmentBootstrapStatus : std::uint8_t {
    Initialized,
    ExistingAuthority,
    InvalidConfiguration,
    OwnershipUnavailable,
    AmbiguousArtifacts,
    SegmentUnavailable,
    CatalogPublishFailed,
    VerificationFailed,
};

struct DeliverySegmentBootstrapResult final {
    DeliverySegmentBootstrapStatus status =
        DeliverySegmentBootstrapStatus::InvalidConfiguration;
    std::optional<DeliverySegmentCatalogIdentity> catalog_identity;
    std::string active_path;

    [[nodiscard]] explicit operator bool() const noexcept {
        return (status == DeliverySegmentBootstrapStatus::Initialized ||
                status ==
                    DeliverySegmentBootstrapStatus::ExistingAuthority) &&
               catalog_identity && !active_path.empty();
    }
};

// Creates generation 1 only when no authority exists and the canonical
// topology is either absent or an empty segment-0 residue from an interrupted
// bootstrap. An existing primary is accepted only after complete selection.
class InterpretationDeliverySegmentBootstrap final {
public:
    [[nodiscard]] static DeliverySegmentBootstrapResult initialize(
        const std::string& delivery_base_path,
        const std::string& catalog_path,
        std::size_t retention_count = 2,
        const DeliverySegmentCatalogCodecLimits& limits = {},
        core::IPersistenceBoundaryObserver* observer = nullptr) noexcept;
};

}  // namespace core::interpretation

#endif
