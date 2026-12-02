#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdint>
#include <span>
#include <vector>

#include "core/InterpretationDeliverySegmentCatalog.h"

namespace {

using namespace core::interpretation;
using namespace lob::domain;
using lob::utils::Sha256;

SourceIdentity source(std::uint16_t channel = 4) {
    const auto session = SessionId::from_text("DLVCAT0001");
    assert(session);
    return {FeedId{2}, ChannelId{channel}, *session, TradingDay{20261004}};
}

Sha256::Digest digest(std::uint8_t seed) {
    Sha256::Digest value{};
    for (std::size_t index = 0; index < value.size(); ++index)
        value[index] = static_cast<std::uint8_t>(seed + index);
    return value;
}

DeliverySegmentDescriptor populated(
    std::uint64_t index, DeliverySegmentState state,
    std::uint64_t first_sequence, std::uint64_t last_sequence,
    std::uint64_t records, std::uint64_t transactions,
    const Sha256::Digest& content, const Sha256::Digest& previous,
    bool starts_with_snapshot = false,
    SourceIdentity identity = source()) {
    DeliverySegmentDescriptor segment;
    segment.segment_index = index;
    segment.state = state;
    segment.committed_bytes = 1000 + records;
    segment.record_count = records;
    segment.transaction_count = transactions;
    segment.first_source = identity;
    segment.last_source = identity;
    segment.first_kinetic_sequence = first_sequence;
    segment.last_kinetic_sequence = last_sequence;
    segment.starts_with_snapshot = starts_with_snapshot;
    segment.content_digest = content;
    segment.previous_segment_digest = previous;
    return segment;
}

DeliverySegmentCatalog canonical(std::uint64_t generation = 12) {
    const auto anchor = digest(90);
    const auto first = digest(1);
    const auto second = digest(34);
    DeliverySegmentDescriptor empty;
    empty.segment_index = 9;
    empty.state = DeliverySegmentState::Active;
    empty.content_digest = Sha256{}.finish();
    empty.previous_segment_digest = second;
    return {generation,
            {populated(7, DeliverySegmentState::Sealed, 100, 105, 10, 1,
                       first, anchor, true),
             populated(8, DeliverySegmentState::Sealed, 106, 110, 5, 0,
                       second, first),
             empty}};
}

void test_round_trip_and_identity() {
    const auto expected = canonical();
    const auto encoded =
        InterpretationDeliverySegmentCatalogCodec::encode(expected);
    assert(encoded);
    assert(encoded->size() ==
           InterpretationDeliverySegmentCatalogCodec::header_size +
               expected.segments.size() *
                   InterpretationDeliverySegmentCatalogCodec::descriptor_size +
               InterpretationDeliverySegmentCatalogCodec::footer_size);
    const auto decoded =
        InterpretationDeliverySegmentCatalogCodec::decode(*encoded);
    assert(decoded);
    assert(decoded.catalog == expected);
    const auto identity =
        InterpretationDeliverySegmentCatalogCodec::artifact_digest(expected);
    assert(identity);
    Sha256 hash;
    hash.update(encoded->data(), encoded->size());
    assert(*identity == hash.finish());
    assert(InterpretationDeliverySegmentCatalogCodec::encode(expected) ==
           encoded);
}

void test_every_truncation_and_corruption_fails_closed() {
    const auto encoded =
        InterpretationDeliverySegmentCatalogCodec::encode(canonical());
    assert(encoded);
    for (std::size_t size = 0; size < encoded->size(); ++size) {
        const auto decoded =
            InterpretationDeliverySegmentCatalogCodec::decode(
                std::span<const std::uint8_t>{*encoded}.first(size));
        assert(!decoded);
    }
    for (std::size_t index = 0; index < encoded->size(); ++index) {
        auto corrupt = *encoded;
        corrupt[index] ^= 0x80;
        assert(!InterpretationDeliverySegmentCatalogCodec::decode(corrupt));
    }

    auto trailing = *encoded;
    trailing.push_back(0);
    const auto extra =
        InterpretationDeliverySegmentCatalogCodec::decode(trailing);
    assert(!extra && extra.error ==
        DeliverySegmentCatalogDecodeError::TrailingBytes);

    auto unsupported = *encoded;
    unsupported[8] = 2;
    const auto version =
        InterpretationDeliverySegmentCatalogCodec::decode(unsupported);
    assert(!version && version.error ==
        DeliverySegmentCatalogDecodeError::UnsupportedFormat);
}

void expect_invalid(const DeliverySegmentCatalog& catalog) {
    assert(!InterpretationDeliverySegmentCatalogCodec::encode(catalog));
}

void test_catalog_invariants_are_codec_gates() {
    expect_invalid({});

    auto value = canonical();
    value.segments[0].state = DeliverySegmentState::Active;
    expect_invalid(value);

    value = canonical();
    value.segments[1].segment_index = 10;
    expect_invalid(value);

    value = canonical();
    value.segments[1].previous_segment_digest = digest(80);
    expect_invalid(value);

    value = canonical();
    value.segments[1].first_kinetic_sequence = 107;
    expect_invalid(value);

    value = canonical();
    value.segments[1].first_source = source(5);
    value.segments[1].last_source = source(5);
    expect_invalid(value);

    value = canonical();
    value.segments.back().state = DeliverySegmentState::Sealed;
    expect_invalid(value);

    value = canonical();
    const auto second_digest = value.segments[1].content_digest;
    value.segments[1] = populated(
        8, DeliverySegmentState::Sealed, 50, 50, 2, 1, second_digest,
        value.segments[0].content_digest, true, source(5));
    assert(InterpretationDeliverySegmentCatalogCodec::encode(value));
}

void test_resource_limits_precede_allocation() {
    const auto value = canonical();
    const auto encoded =
        InterpretationDeliverySegmentCatalogCodec::encode(value);
    assert(encoded);

    DeliverySegmentCatalogCodecLimits limits;
    limits.delivery.maximum_segments = 2;
    assert(!InterpretationDeliverySegmentCatalogCodec::encode(value, limits));
    const auto count_limited =
        InterpretationDeliverySegmentCatalogCodec::decode(*encoded, limits);
    assert(!count_limited && count_limited.error ==
        DeliverySegmentCatalogDecodeError::LimitExceeded);

    limits = {};
    limits.maximum_catalog_bytes = encoded->size() - 1;
    assert(!InterpretationDeliverySegmentCatalogCodec::encode(value, limits));
    const auto byte_limited =
        InterpretationDeliverySegmentCatalogCodec::decode(*encoded, limits);
    assert(!byte_limited && byte_limited.error ==
        DeliverySegmentCatalogDecodeError::LimitExceeded);

    limits = {};
    limits.delivery.maximum_total_bytes = 1000;
    assert(!InterpretationDeliverySegmentCatalogCodec::encode(value, limits));
    const auto content_limited =
        InterpretationDeliverySegmentCatalogCodec::decode(*encoded, limits);
    assert(!content_limited && content_limited.error ==
        DeliverySegmentCatalogDecodeError::LimitExceeded);
}

void test_capacity_is_the_stricter_structural_limit() {
    DeliverySegmentCatalogCodecLimits limits;
    limits.delivery.maximum_segments = 5;
    limits.maximum_catalog_bytes =
        InterpretationDeliverySegmentCatalogCodec::header_size +
        2 * InterpretationDeliverySegmentCatalogCodec::descriptor_size +
        InterpretationDeliverySegmentCatalogCodec::footer_size;
    assert(InterpretationDeliverySegmentCatalogCodec::maximum_segment_count(
               limits) == 2);
    limits.delivery.maximum_segments = 1;
    assert(InterpretationDeliverySegmentCatalogCodec::maximum_segment_count(
               limits) == 1);
    limits.maximum_catalog_bytes =
        InterpretationDeliverySegmentCatalogCodec::header_size +
        InterpretationDeliverySegmentCatalogCodec::footer_size;
    assert(InterpretationDeliverySegmentCatalogCodec::maximum_segment_count(
               limits) == 0);
}

}  // namespace

int main() {
    test_round_trip_and_identity();
    test_every_truncation_and_corruption_fails_closed();
    test_catalog_invariants_are_codec_gates();
    test_resource_limits_precede_allocation();
    test_capacity_is_the_stricter_structural_limit();
    return 0;
}
