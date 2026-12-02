#ifndef CORE_INTERPRETATION_DELIVERY_CATALOG_CHAIN_H
#define CORE_INTERPRETATION_DELIVERY_CATALOG_CHAIN_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "utils/Sha256.h"

namespace core::interpretation {

struct DeliveryCatalogEpochDescriptor final {
    std::uint64_t epoch_index = 0;
    std::uint64_t first_segment_index = 0;
    std::uint64_t segment_count = 0;
    std::uint64_t catalog_generation = 0;
    lob::utils::Sha256::Digest catalog_digest{};
    lob::utils::Sha256::Digest previous_catalog_digest{};

    [[nodiscard]] friend bool operator==(
        const DeliveryCatalogEpochDescriptor&,
        const DeliveryCatalogEpochDescriptor&) = default;
};

struct DeliveryCatalogChain final {
    std::uint64_t generation = 0;
    std::vector<DeliveryCatalogEpochDescriptor> sealed_epochs;
    std::uint64_t active_epoch_index = 0;
    std::uint64_t active_first_segment_index = 0;
    std::uint64_t active_segment_count = 0;
    std::uint64_t active_catalog_generation = 0;
    lob::utils::Sha256::Digest active_catalog_digest{};
    lob::utils::Sha256::Digest active_previous_catalog_digest{};

    [[nodiscard]] friend bool operator==(
        const DeliveryCatalogChain&,
        const DeliveryCatalogChain&) = default;
};

struct DeliveryCatalogChainLimits final {
    std::size_t maximum_sealed_epochs = 4096;
    std::uint64_t maximum_total_segments = UINT64_C(1) << 32;
    std::uint64_t maximum_chain_bytes = UINT64_C(1) << 20;
};

enum class DeliveryCatalogChainError : std::uint8_t {
    None,
    InvalidStructure,
    LimitExceeded,
    ContinuityViolation,
    DigestChainViolation,
};

enum class DeliveryCatalogChainDecodeError : std::uint8_t {
    None,
    Truncated,
    UnsupportedFormat,
    InvalidStructure,
    LimitExceeded,
    ContinuityViolation,
    DigestChainViolation,
    DigestMismatch,
    TrailingBytes,
};

struct DeliveryCatalogChainDecodeResult final {
    std::optional<DeliveryCatalogChain> chain;
    DeliveryCatalogChainDecodeError error =
        DeliveryCatalogChainDecodeError::None;

    [[nodiscard]] explicit operator bool() const noexcept {
        return chain.has_value();
    }
};

// Pure format-1 codec for a bounded manifest of immutable catalog epochs and
// one active format-1 catalog. It performs no filesystem mutation.
class InterpretationDeliveryCatalogChainCodec final {
public:
    static constexpr std::uint32_t format_version = 1;
    static constexpr std::size_t header_size = 144;
    static constexpr std::size_t descriptor_size = 96;
    static constexpr std::size_t footer_size = 32;

    [[nodiscard]] static DeliveryCatalogChainError validate(
        const DeliveryCatalogChain& chain,
        const DeliveryCatalogChainLimits& limits = {}) noexcept;
    [[nodiscard]] static std::optional<std::vector<std::uint8_t>> encode(
        const DeliveryCatalogChain& chain,
        const DeliveryCatalogChainLimits& limits = {});
    [[nodiscard]] static DeliveryCatalogChainDecodeResult decode(
        std::span<const std::uint8_t> bytes,
        const DeliveryCatalogChainLimits& limits = {}) noexcept;
    [[nodiscard]] static std::optional<lob::utils::Sha256::Digest>
    artifact_digest(
        const DeliveryCatalogChain& chain,
        const DeliveryCatalogChainLimits& limits = {});
};

}  // namespace core::interpretation

#endif
