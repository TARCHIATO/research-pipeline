#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <span>
#include <vector>

#include "core/JournalBatchCodec.h"
#include "utils/Sha256.h"

namespace {

using namespace lob::domain;
using core::journal::JournalBatchCodec;
using core::journal::JournalBatchLimits;
using core::portable::DecodeError;

SourceContext context(std::uint64_t feed_sequence, FeedId feed = FeedId{1}) {
    const auto session = SessionId::from_text("JOURNAL002");
    assert(session);
    return {{feed, ChannelId{2}, *session, TradingDay{20260821}},
            FeedSequence{feed_sequence}, ExchangeTimestamp{feed_sequence * 1000},
            std::nullopt, std::nullopt, VenueInstrumentId{77},
            VenueTrackingNumber{9}};
}

Price price(std::int64_t value) {
    const auto parsed = Price::from(value, 4);
    assert(parsed);
    return *parsed;
}

std::vector<NormalizedEvent> events() {
    return {
        {context(10), InstrumentDirectoryEvent{
            InstrumentId{0}, VenueInstrumentId{77}, *Symbol::from("FULL"), 4,
            Quantity{100}}},
        {context(11), AddOrderEvent{
            InstrumentId{0}, OrderId{1001}, Side::Buy, Quantity{50},
            price(101), std::nullopt}},
        {context(12), ExecuteOrderEvent{
            OrderId{1001}, Quantity{10}, MatchId{9001}, std::nullopt, false}},
    };
}

std::uint32_t read_u32(const std::vector<std::uint8_t>& bytes,
                       std::size_t offset) {
    return static_cast<std::uint32_t>(bytes[offset]) |
           (static_cast<std::uint32_t>(bytes[offset + 1]) << 8) |
           (static_cast<std::uint32_t>(bytes[offset + 2]) << 16) |
           (static_cast<std::uint32_t>(bytes[offset + 3]) << 24);
}

void write_u64(std::vector<std::uint8_t>& bytes, std::size_t offset,
               std::uint64_t value) {
    for (std::size_t index = 0; index < 8; ++index) {
        bytes[offset + index] = static_cast<std::uint8_t>(value >> (index * 8));
    }
}

void resign(std::vector<std::uint8_t>& bytes) {
    lob::utils::Sha256 hash;
    const std::size_t digest_offset = bytes.size() - JournalBatchCodec::footer_size;
    hash.update(bytes.data(), digest_offset);
    const auto digest = hash.finish();
    std::copy(digest.begin(), digest.end(), bytes.begin() + digest_offset);
}

std::vector<std::uint8_t> encoded_batch(std::uint64_t first = 100) {
    const auto encoded = JournalBatchCodec::encode(events(), first);
    assert(encoded);
    return *encoded;
}

void test_complete_batch_round_trip_is_canonical() {
    const auto bytes = encoded_batch();
    const auto decoded = JournalBatchCodec::decode_one(bytes);
    assert(decoded && decoded.consumed == bytes.size());
    assert(decoded.batch->first_journal_sequence == 100);
    assert(decoded.batch->last_journal_sequence == 102);
    assert(decoded.batch->events.size() == 3);
    assert(decoded.batch->source == events().front().context.source);
    const auto reencoded = JournalBatchCodec::encode(
        decoded.batch->events, decoded.batch->first_journal_sequence);
    assert(reencoded && *reencoded == bytes);
    const std::array<std::uint8_t, 8> commit{
        'L', 'O', 'B', 'C', 'M', 'T', '2', 0};
    assert(std::equal(commit.begin(), commit.end(), bytes.end() - commit.size()));
}

void test_concatenated_batches_are_independently_consumed() {
    const auto first = encoded_batch(100);
    const auto second = encoded_batch(103);
    std::vector<std::uint8_t> stream = first;
    stream.insert(stream.end(), second.begin(), second.end());
    const auto decoded_first = JournalBatchCodec::decode_one(stream);
    assert(decoded_first && decoded_first.consumed == first.size());
    const auto decoded_second = JournalBatchCodec::decode_one(
        std::span<const std::uint8_t>{stream}.subspan(decoded_first.consumed));
    assert(decoded_second && decoded_second.consumed == second.size());
    assert(decoded_second.batch->first_journal_sequence == 103);
}

void test_every_uncommitted_prefix_is_truncated() {
    const auto bytes = encoded_batch();
    for (std::size_t size = 0; size < bytes.size(); ++size) {
        const auto decoded = JournalBatchCodec::decode_one(
            std::span<const std::uint8_t>{bytes.data(), size});
        assert(!decoded && decoded.error == DecodeError::Truncated &&
               decoded.consumed == 0);
    }
}

void test_corruption_and_invalid_metadata_fail_closed() {
    auto payload = encoded_batch();
    payload[JournalBatchCodec::header_size + 5] ^= 1;
    assert(JournalBatchCodec::decode_one(payload).error == DecodeError::InvalidRecord);

    auto digest = encoded_batch();
    digest[digest.size() - JournalBatchCodec::footer_size] ^= 1;
    assert(JournalBatchCodec::decode_one(digest).error == DecodeError::InvalidRecord);

    auto commit = encoded_batch();
    commit.back() ^= 1;
    assert(JournalBatchCodec::decode_one(commit).error == DecodeError::InvalidRecord);

    auto unsupported = encoded_batch();
    unsupported[8] = 3;
    assert(JournalBatchCodec::decode_one(unsupported).error ==
           DecodeError::UnsupportedRecord);

    auto sequence = encoded_batch();
    write_u64(sequence, 40, 999);
    resign(sequence);
    assert(JournalBatchCodec::decode_one(sequence).error == DecodeError::InvalidRecord);
}

void test_source_identity_and_limits_are_enforced() {
    auto mixed = events();
    mixed.back().context = context(12, FeedId{9});
    assert(!JournalBatchCodec::encode(mixed, 100));
    assert(!JournalBatchCodec::encode(std::span<const NormalizedEvent>{}, 100));
    assert(!JournalBatchCodec::encode(
        events(), std::numeric_limits<std::uint64_t>::max() - 1));

    const auto bytes = encoded_batch();
    JournalBatchLimits limits;
    limits.maximum_batch_bytes = bytes.size() - 1;
    assert(JournalBatchCodec::decode_one(bytes, limits).error ==
           DecodeError::RecordTooLarge);
    limits = {};
    limits.maximum_event_count = 2;
    assert(JournalBatchCodec::decode_one(bytes, limits).error ==
           DecodeError::RecordTooLarge);
    limits = {};
    limits.maximum_event_bytes = 1;
    assert(JournalBatchCodec::decode_one(bytes, limits).error ==
           DecodeError::RecordTooLarge);

    auto mismatched_source = bytes;
    const std::size_t first_event_size = read_u32(
        mismatched_source, JournalBatchCodec::header_size);
    const std::size_t second_event = JournalBatchCodec::header_size + 4 +
                                     first_event_size;
    mismatched_source[second_event + 4 + 1] ^= 1;
    resign(mismatched_source);
    assert(JournalBatchCodec::decode_one(mismatched_source).error ==
           DecodeError::InvalidRecord);
}

}  // namespace

int main() {
    test_complete_batch_round_trip_is_canonical();
    test_concatenated_batches_are_independently_consumed();
    test_every_uncommitted_prefix_is_truncated();
    test_corruption_and_invalid_metadata_fail_closed();
    test_source_identity_and_limits_are_enforced();
    std::cout << "Journal batch codec tests passed\n";
    return 0;
}
