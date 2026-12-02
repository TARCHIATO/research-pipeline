#include "core/InterpretationDeliveryCatalogChain.h"

#include <algorithm>
#include <array>
#include <limits>
#include <new>
#include <utility>

#include "core/PortableBinary.h"

namespace core::interpretation {
namespace {

using ChainError = DeliveryCatalogChainError;
using DecodeError = DeliveryCatalogChainDecodeError;
using Digest = lob::utils::Sha256::Digest;

constexpr std::array<std::uint8_t, 8> magic{
    'L', 'O', 'B', 'D', 'C', 'H', 'N', '1'};

bool zero_digest(const Digest& value) noexcept {
    return std::all_of(value.begin(), value.end(), [](std::uint8_t byte) {
        return byte == 0;
    });
}

Digest digest(std::span<const std::uint8_t> bytes) noexcept {
    lob::utils::Sha256 hash;
    hash.update(bytes.data(), bytes.size());
    return hash.finish();
}

DecodeError map_error(ChainError error) noexcept {
    switch (error) {
    case ChainError::None: return DecodeError::None;
    case ChainError::InvalidStructure: return DecodeError::InvalidStructure;
    case ChainError::LimitExceeded: return DecodeError::LimitExceeded;
    case ChainError::ContinuityViolation:
        return DecodeError::ContinuityViolation;
    case ChainError::DigestChainViolation:
        return DecodeError::DigestChainViolation;
    }
    return DecodeError::InvalidStructure;
}

DeliveryCatalogChainDecodeResult failure(DecodeError error) noexcept {
    return {std::nullopt, error};
}

std::optional<std::uint64_t> encoded_size(
    std::size_t count,
    const DeliveryCatalogChainLimits& limits) noexcept {
    if (count > limits.maximum_sealed_epochs ||
        count > std::numeric_limits<std::uint32_t>::max())
        return std::nullopt;
    const auto maximum = std::numeric_limits<std::uint64_t>::max();
    if (count > (maximum -
                 InterpretationDeliveryCatalogChainCodec::header_size -
                 InterpretationDeliveryCatalogChainCodec::footer_size) /
                    InterpretationDeliveryCatalogChainCodec::descriptor_size)
        return std::nullopt;
    const auto bytes = static_cast<std::uint64_t>(
        InterpretationDeliveryCatalogChainCodec::header_size) +
        static_cast<std::uint64_t>(count) *
            InterpretationDeliveryCatalogChainCodec::descriptor_size +
        InterpretationDeliveryCatalogChainCodec::footer_size;
    if (bytes > limits.maximum_chain_bytes ||
        bytes > std::numeric_limits<std::size_t>::max())
        return std::nullopt;
    return bytes;
}

}  // namespace

DeliveryCatalogChainError InterpretationDeliveryCatalogChainCodec::validate(
    const DeliveryCatalogChain& chain,
    const DeliveryCatalogChainLimits& limits) noexcept {
    if (chain.generation == 0 || chain.active_segment_count == 0 ||
        chain.active_catalog_generation == 0 ||
        zero_digest(chain.active_catalog_digest))
        return ChainError::InvalidStructure;
    if (chain.sealed_epochs.size() > limits.maximum_sealed_epochs)
        return ChainError::LimitExceeded;

    std::uint64_t expected_first = 0;
    Digest expected_previous{};
    for (std::size_t index = 0; index < chain.sealed_epochs.size(); ++index) {
        const auto& epoch = chain.sealed_epochs[index];
        if (epoch.epoch_index != index || epoch.segment_count == 0 ||
            epoch.catalog_generation == 0 ||
            zero_digest(epoch.catalog_digest))
            return ChainError::InvalidStructure;
        if (epoch.first_segment_index != expected_first)
            return ChainError::ContinuityViolation;
        if (epoch.previous_catalog_digest != expected_previous)
            return ChainError::DigestChainViolation;
        if (epoch.segment_count >
            std::numeric_limits<std::uint64_t>::max() - expected_first)
            return ChainError::LimitExceeded;
        expected_first += epoch.segment_count;
        if (expected_first > limits.maximum_total_segments)
            return ChainError::LimitExceeded;
        expected_previous = epoch.catalog_digest;
    }

    if (chain.active_epoch_index != chain.sealed_epochs.size() ||
        chain.active_first_segment_index != expected_first)
        return ChainError::ContinuityViolation;
    if (chain.active_previous_catalog_digest != expected_previous)
        return ChainError::DigestChainViolation;
    if (chain.active_segment_count >
        std::numeric_limits<std::uint64_t>::max() - expected_first)
        return ChainError::LimitExceeded;
    if (expected_first + chain.active_segment_count >
        limits.maximum_total_segments)
        return ChainError::LimitExceeded;
    return ChainError::None;
}

std::optional<std::vector<std::uint8_t>>
InterpretationDeliveryCatalogChainCodec::encode(
    const DeliveryCatalogChain& chain,
    const DeliveryCatalogChainLimits& limits) {
    if (validate(chain, limits) != ChainError::None) return std::nullopt;
    const auto total_bytes = encoded_size(chain.sealed_epochs.size(), limits);
    if (!total_bytes) return std::nullopt;

    portable::BinaryWriter writer(static_cast<std::size_t>(*total_bytes));
    writer.raw(magic);
    writer.u32(format_version);
    writer.u32(header_size);
    writer.u64(*total_bytes);
    writer.u64(chain.generation);
    writer.u32(static_cast<std::uint32_t>(chain.sealed_epochs.size()));
    writer.u32(descriptor_size);
    writer.u64(chain.active_epoch_index);
    writer.u64(chain.active_first_segment_index);
    writer.u64(chain.active_segment_count);
    writer.u64(chain.active_catalog_generation);
    writer.raw(chain.active_catalog_digest);
    writer.raw(chain.active_previous_catalog_digest);
    constexpr std::array<std::uint8_t, 8> reserved{};
    writer.raw(reserved);
    for (const auto& epoch : chain.sealed_epochs) {
        writer.u64(epoch.epoch_index);
        writer.u64(epoch.first_segment_index);
        writer.u64(epoch.segment_count);
        writer.u64(epoch.catalog_generation);
        writer.raw(epoch.catalog_digest);
        writer.raw(epoch.previous_catalog_digest);
    }
    if (writer.bytes().size() != *total_bytes - footer_size)
        return std::nullopt;
    writer.raw(digest(writer.bytes()));
    if (writer.bytes().size() != *total_bytes) return std::nullopt;
    return writer.take();
}

DeliveryCatalogChainDecodeResult
InterpretationDeliveryCatalogChainCodec::decode(
    std::span<const std::uint8_t> bytes,
    const DeliveryCatalogChainLimits& limits) noexcept {
    try {
        if (bytes.size() < header_size)
            return failure(DecodeError::Truncated);
        portable::BinaryReader header{bytes.first(header_size)};
        std::array<std::uint8_t, 8> decoded_magic{};
        std::array<std::uint8_t, 8> reserved{};
        std::uint32_t version = 0;
        std::uint32_t decoded_header_size = 0;
        std::uint32_t count = 0;
        std::uint32_t decoded_descriptor_size = 0;
        std::uint64_t total_bytes = 0;
        DeliveryCatalogChain chain;
        if (!header.raw(decoded_magic) || !header.u32(version) ||
            !header.u32(decoded_header_size) || !header.u64(total_bytes) ||
            !header.u64(chain.generation) || !header.u32(count) ||
            !header.u32(decoded_descriptor_size) ||
            !header.u64(chain.active_epoch_index) ||
            !header.u64(chain.active_first_segment_index) ||
            !header.u64(chain.active_segment_count) ||
            !header.u64(chain.active_catalog_generation) ||
            !header.raw(chain.active_catalog_digest) ||
            !header.raw(chain.active_previous_catalog_digest) ||
            !header.raw(reserved) || !header.finish())
            return failure(DecodeError::Truncated);
        if (decoded_magic != magic || version != format_version)
            return failure(DecodeError::UnsupportedFormat);
        if (decoded_header_size != header_size ||
            decoded_descriptor_size != descriptor_size ||
            reserved != std::array<std::uint8_t, 8>{})
            return failure(DecodeError::InvalidStructure);
        if (count > limits.maximum_sealed_epochs ||
            total_bytes > limits.maximum_chain_bytes)
            return failure(DecodeError::LimitExceeded);
        const auto expected = encoded_size(count, limits);
        if (!expected) return failure(DecodeError::LimitExceeded);
        if (total_bytes != *expected)
            return failure(DecodeError::InvalidStructure);
        if (bytes.size() < total_bytes)
            return failure(DecodeError::Truncated);
        if (bytes.size() > total_bytes)
            return failure(DecodeError::TrailingBytes);

        Digest stored_digest{};
        for (std::size_t index = 0; index < stored_digest.size(); ++index)
            stored_digest[index] = bytes[bytes.size() - footer_size + index];
        if (stored_digest != digest(bytes.first(bytes.size() - footer_size)))
            return failure(DecodeError::DigestMismatch);

        portable::BinaryReader descriptors{bytes.subspan(
            header_size, bytes.size() - header_size - footer_size)};
        chain.sealed_epochs.reserve(count);
        for (std::uint32_t index = 0; index < count; ++index) {
            DeliveryCatalogEpochDescriptor epoch;
            if (!descriptors.u64(epoch.epoch_index) ||
                !descriptors.u64(epoch.first_segment_index) ||
                !descriptors.u64(epoch.segment_count) ||
                !descriptors.u64(epoch.catalog_generation) ||
                !descriptors.raw(epoch.catalog_digest) ||
                !descriptors.raw(epoch.previous_catalog_digest))
                return failure(DecodeError::Truncated);
            chain.sealed_epochs.push_back(std::move(epoch));
        }
        if (!descriptors.finish())
            return failure(DecodeError::InvalidStructure);
        const auto validated = validate(chain, limits);
        if (validated != ChainError::None)
            return failure(map_error(validated));
        return {std::move(chain), DecodeError::None};
    } catch (const std::bad_alloc&) {
        return failure(DecodeError::LimitExceeded);
    } catch (...) {
        return failure(DecodeError::InvalidStructure);
    }
}

std::optional<lob::utils::Sha256::Digest>
InterpretationDeliveryCatalogChainCodec::artifact_digest(
    const DeliveryCatalogChain& chain,
    const DeliveryCatalogChainLimits& limits) {
    const auto encoded = encode(chain, limits);
    if (!encoded) return std::nullopt;
    return digest(*encoded);
}

}  // namespace core::interpretation
