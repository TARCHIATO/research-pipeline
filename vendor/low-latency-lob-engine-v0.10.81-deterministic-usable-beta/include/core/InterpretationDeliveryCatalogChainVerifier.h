#ifndef CORE_INTERPRETATION_DELIVERY_CATALOG_CHAIN_VERIFIER_H
#define CORE_INTERPRETATION_DELIVERY_CATALOG_CHAIN_VERIFIER_H

#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>

#include "core/InterpretationDeliveryCatalogChain.h"
#include "core/InterpretationDeliverySegmentCatalog.h"

namespace core::interpretation {

struct DeliveryCatalogChainVerificationLimits final {
    DeliveryCatalogChainLimits chain{};
    DeliverySegmentCatalogCodecLimits catalog{};
    std::uint64_t maximum_total_bytes = UINT64_C(1) << 50;
};

enum class DeliveryCatalogChainVerificationStatus : std::uint8_t {
    Complete,
    ChainInvalid,
    CatalogCountMismatch,
    CatalogInvalid,
    CatalogGenerationMismatch,
    CatalogDigestMismatch,
    CatalogRangeMismatch,
    CatalogStateMismatch,
    SegmentContinuityViolation,
    LimitExceeded,
};

struct DeliveryCatalogChainVerification final {
    DeliveryCatalogChainVerificationStatus status =
        DeliveryCatalogChainVerificationStatus::ChainInvalid;
    DeliveryCatalogChainError chain_error =
        DeliveryCatalogChainError::None;
    std::size_t failed_catalog_index =
        std::numeric_limits<std::size_t>::max();
    std::size_t catalogs_verified = 0;
    std::uint64_t segments_verified = 0;
    std::uint64_t total_bytes = 0;
    std::uint64_t total_records = 0;
    std::uint64_t total_transactions = 0;

    [[nodiscard]] explicit operator bool() const noexcept {
        return status == DeliveryCatalogChainVerificationStatus::Complete;
    }
};

// Verifies the complete in-memory artifact graph bound by a format-1 chain.
// It performs no filesystem I/O and never mutates a catalog or segment.
class InterpretationDeliveryCatalogChainVerifier final {
public:
    [[nodiscard]] static DeliveryCatalogChainVerification verify(
        const DeliveryCatalogChain& chain,
        std::span<const DeliverySegmentCatalogIdentity> catalogs,
        const DeliveryCatalogChainVerificationLimits& limits = {}) noexcept;
};

}  // namespace core::interpretation

#endif
