#ifdef NDEBUG
#undef NDEBUG
#endif

#include <cassert>
#include <cstdint>
#include <span>

#include "core/InterpretationDeliveryCatalogChain.h"

namespace {

using namespace core::interpretation;
using Digest = lob::utils::Sha256::Digest;

Digest digest(std::uint8_t seed) {
    Digest value{};
    for (std::size_t index = 0; index < value.size(); ++index)
        value[index] = static_cast<std::uint8_t>(seed + index);
    return value;
}

DeliveryCatalogChain canonical() {
    const auto first = digest(1);
    const auto second = digest(41);
    return {
        12,
        {
            {0, 0, 3, 10, first, {}},
            {1, 3, 2, 11, second, first},
        },
        2,
        5,
        4,
        12,
        digest(81),
        second,
    };
}

void expect_invalid(const DeliveryCatalogChain& chain) {
    assert(!InterpretationDeliveryCatalogChainCodec::encode(chain));
}

void test_round_trip_and_identity() {
    const auto expected = canonical();
    const auto encoded =
        InterpretationDeliveryCatalogChainCodec::encode(expected);
    assert(encoded);
    assert(encoded->size() ==
           InterpretationDeliveryCatalogChainCodec::header_size +
               2 * InterpretationDeliveryCatalogChainCodec::descriptor_size +
               InterpretationDeliveryCatalogChainCodec::footer_size);
    const auto decoded =
        InterpretationDeliveryCatalogChainCodec::decode(*encoded);
    assert(decoded);
    assert(decoded.chain == expected);
    assert(InterpretationDeliveryCatalogChainCodec::encode(expected) ==
           encoded);
    assert(InterpretationDeliveryCatalogChainCodec::artifact_digest(expected));

    DeliveryCatalogChain first_epoch{
        1, {}, 0, 0, 1, 1, digest(99), {}};
    assert(InterpretationDeliveryCatalogChainCodec::validate(first_epoch) ==
           DeliveryCatalogChainError::None);
    assert(InterpretationDeliveryCatalogChainCodec::encode(first_epoch));
}

void test_every_truncation_and_corruption_fails_closed() {
    const auto encoded =
        InterpretationDeliveryCatalogChainCodec::encode(canonical());
    assert(encoded);
    for (std::size_t size = 0; size < encoded->size(); ++size) {
        const auto decoded = InterpretationDeliveryCatalogChainCodec::decode(
            std::span<const std::uint8_t>{*encoded}.first(size));
        assert(!decoded);
    }
    for (std::size_t index = 0; index < encoded->size(); ++index) {
        auto corrupt = *encoded;
        corrupt[index] ^= 0x80;
        assert(!InterpretationDeliveryCatalogChainCodec::decode(corrupt));
    }

    auto trailing = *encoded;
    trailing.push_back(0);
    const auto extra =
        InterpretationDeliveryCatalogChainCodec::decode(trailing);
    assert(!extra && extra.error ==
        DeliveryCatalogChainDecodeError::TrailingBytes);

    auto unsupported = *encoded;
    unsupported[8] = 2;
    const auto version =
        InterpretationDeliveryCatalogChainCodec::decode(unsupported);
    assert(!version && version.error ==
        DeliveryCatalogChainDecodeError::UnsupportedFormat);
}

void test_chain_invariants_are_codec_gates() {
    auto value = canonical();
    value.generation = 0;
    expect_invalid(value);

    value = canonical();
    value.sealed_epochs[0].epoch_index = 1;
    expect_invalid(value);

    value = canonical();
    value.sealed_epochs[1].first_segment_index = 4;
    assert(InterpretationDeliveryCatalogChainCodec::validate(value) ==
           DeliveryCatalogChainError::ContinuityViolation);

    value = canonical();
    value.sealed_epochs[1].previous_catalog_digest = {};
    assert(InterpretationDeliveryCatalogChainCodec::validate(value) ==
           DeliveryCatalogChainError::DigestChainViolation);

    value = canonical();
    value.active_epoch_index = 1;
    expect_invalid(value);

    value = canonical();
    value.active_first_segment_index = 6;
    expect_invalid(value);

    value = canonical();
    value.active_previous_catalog_digest = value.sealed_epochs[0].catalog_digest;
    expect_invalid(value);

    value = canonical();
    value.active_segment_count = 0;
    expect_invalid(value);

    value = canonical();
    value.active_catalog_digest = {};
    expect_invalid(value);
}

void test_resource_limits_precede_allocation() {
    const auto value = canonical();
    const auto encoded =
        InterpretationDeliveryCatalogChainCodec::encode(value);
    assert(encoded);

    DeliveryCatalogChainLimits limits;
    limits.maximum_sealed_epochs = 1;
    assert(!InterpretationDeliveryCatalogChainCodec::encode(value, limits));
    const auto epoch_limited =
        InterpretationDeliveryCatalogChainCodec::decode(*encoded, limits);
    assert(!epoch_limited && epoch_limited.error ==
        DeliveryCatalogChainDecodeError::LimitExceeded);

    limits = {};
    limits.maximum_total_segments = 8;
    assert(!InterpretationDeliveryCatalogChainCodec::encode(value, limits));
    const auto segment_limited =
        InterpretationDeliveryCatalogChainCodec::decode(*encoded, limits);
    assert(!segment_limited && segment_limited.error ==
        DeliveryCatalogChainDecodeError::LimitExceeded);

    limits = {};
    limits.maximum_chain_bytes = encoded->size() - 1;
    assert(!InterpretationDeliveryCatalogChainCodec::encode(value, limits));
    const auto byte_limited =
        InterpretationDeliveryCatalogChainCodec::decode(*encoded, limits);
    assert(!byte_limited && byte_limited.error ==
        DeliveryCatalogChainDecodeError::LimitExceeded);
}

}  // namespace

int main() {
    test_round_trip_and_identity();
    test_every_truncation_and_corruption_fails_closed();
    test_chain_invariants_are_codec_gates();
    test_resource_limits_precede_allocation();
    return 0;
}
