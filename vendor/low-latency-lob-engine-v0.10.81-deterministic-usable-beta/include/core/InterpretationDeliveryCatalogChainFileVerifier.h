#ifndef CORE_INTERPRETATION_DELIVERY_CATALOG_CHAIN_FILE_VERIFIER_H
#define CORE_INTERPRETATION_DELIVERY_CATALOG_CHAIN_FILE_VERIFIER_H

#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string>

#include "core/InterpretationDeliveryCatalogChainVerifier.h"

namespace core::interpretation {

enum class DeliveryCatalogChainFileStatus : std::uint8_t {
    Complete,
    InvalidConfiguration,
    ArtifactGraphInvalid,
    MissingSegment,
    SegmentIoError,
    SegmentInvalid,
    SegmentDescriptorMismatch,
    LimitExceeded,
};

struct DeliveryCatalogChainFileVerification final {
    DeliveryCatalogChainFileStatus status =
        DeliveryCatalogChainFileStatus::InvalidConfiguration;
    DeliveryCatalogChainVerification graph{};
    std::size_t failed_catalog_index =
        std::numeric_limits<std::size_t>::max();
    std::uint64_t failed_segment_index =
        std::numeric_limits<std::uint64_t>::max();
    std::uint64_t segments_verified = 0;

    [[nodiscard]] explicit operator bool() const noexcept {
        return status == DeliveryCatalogChainFileStatus::Complete;
    }
};

// Exact, read-only verification for a quiescent chain topology. A live active
// segment that has advanced beyond its catalog descriptor is intentionally a
// mismatch; append-prefix authority selection remains a separate concern.
class InterpretationDeliveryCatalogChainFileVerifier final {
public:
    [[nodiscard]] static DeliveryCatalogChainFileVerification verify_exact(
        const std::string& delivery_base_path,
        const DeliveryCatalogChain& chain,
        std::span<const DeliverySegmentCatalogIdentity> catalogs,
        const DeliveryCatalogChainVerificationLimits& limits = {}) noexcept;
};

}  // namespace core::interpretation

#endif
