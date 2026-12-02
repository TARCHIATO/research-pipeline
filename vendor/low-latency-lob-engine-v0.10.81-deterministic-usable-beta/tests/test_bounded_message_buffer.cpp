#include <array>
#include <cassert>
#include <cstdint>
#include <vector>

#include "net/BoundedMessageBuffer.h"

namespace {

using Buffer = net::BoundedMessageBuffer;

void test_out_of_order_insert_and_contiguous_drain() {
    Buffer buffer({4, 16});
    const std::array<std::uint8_t, 2> eleven{{1, 1}};
    const std::array<std::uint8_t, 2> twelve{{1, 2}};
    const std::array<std::uint8_t, 2> thirteen{{1, 3}};
    assert(buffer.insert(13, thirteen.data(), thirteen.size()) ==
           Buffer::InsertResult::Inserted);
    assert(buffer.insert(11, eleven.data(), eleven.size()) ==
           Buffer::InsertResult::Inserted);
    assert(buffer.insert(12, twelve.data(), twelve.size()) ==
           Buffer::InsertResult::Inserted);
    assert(buffer.lowest_sequence() == 11);

    std::uint64_t expected = 11;
    std::vector<std::uint64_t> delivered;
    const auto result = buffer.drain_contiguous(
        expected, [&](std::uint64_t sequence, const std::uint8_t* data,
                      std::uint16_t length) {
            assert(data != nullptr && length == 2 && data[1] == sequence - 10);
            delivered.push_back(sequence);
            return true;
        });
    assert((delivered == std::vector<std::uint64_t>{11, 12, 13}));
    assert(result.messages == 3 && result.bytes == 6);
    assert(!result.delivery_rejected && expected == 14);
    assert(buffer.size() == 0 && buffer.bytes() == 0);
}

void test_duplicate_and_conflicting_duplicate() {
    Buffer buffer({2, 8});
    const std::array<std::uint8_t, 2> first{{1, 2}};
    const std::array<std::uint8_t, 2> conflict{{1, 3}};
    assert(buffer.insert(7, first.data(), first.size()) ==
           Buffer::InsertResult::Inserted);
    assert(buffer.insert(7, first.data(), first.size()) ==
           Buffer::InsertResult::Duplicate);
    assert(buffer.insert(7, conflict.data(), conflict.size()) ==
           Buffer::InsertResult::ConflictingDuplicate);
    assert(buffer.size() == 1 && buffer.bytes() == 2);
}

void test_capacity_and_invalid_payload() {
    Buffer messages({1, 8});
    const std::uint8_t byte = 1;
    assert(messages.insert(1, &byte, 1) == Buffer::InsertResult::Inserted);
    assert(messages.insert(2, &byte, 1) ==
           Buffer::InsertResult::MessageCapacityExceeded);

    Buffer bytes({4, 3});
    const std::array<std::uint8_t, 2> payload{{1, 2}};
    assert(bytes.insert(1, payload.data(), payload.size()) ==
           Buffer::InsertResult::Inserted);
    assert(bytes.insert(2, payload.data(), payload.size()) ==
           Buffer::InsertResult::ByteCapacityExceeded);
    assert(bytes.insert(3, nullptr, 1) ==
           Buffer::InsertResult::InvalidPayload);
    assert(bytes.insert(3, nullptr, 0) == Buffer::InsertResult::Inserted);
}

void test_delivery_rejection_retains_message() {
    Buffer buffer({2, 8});
    const std::uint8_t byte = 7;
    assert(buffer.insert(5, &byte, 1) == Buffer::InsertResult::Inserted);
    std::uint64_t expected = 5;
    const auto rejected = buffer.drain_contiguous(
        expected, [](std::uint64_t, const std::uint8_t*, std::uint16_t) {
            return false;
        });
    assert(rejected.delivery_rejected && rejected.messages == 0);
    assert(expected == 5 && buffer.contains(5));

    const auto accepted = buffer.drain_contiguous(
        expected, [](std::uint64_t, const std::uint8_t*, std::uint16_t) {
            return true;
        });
    assert(!accepted.delivery_rejected && accepted.messages == 1);
    assert(expected == 6 && buffer.size() == 0);
}

void test_compaction_reuses_consumed_bytes() {
    Buffer buffer({3, 6});
    const std::array<std::uint8_t, 2> payload{{4, 2}};
    assert(buffer.insert(1, payload.data(), 2) == Buffer::InsertResult::Inserted);
    assert(buffer.insert(3, payload.data(), 2) == Buffer::InsertResult::Inserted);
    std::uint64_t expected = 1;
    const auto first = buffer.drain_contiguous(
        expected, [](std::uint64_t, const std::uint8_t*, std::uint16_t) {
            return true;
        });
    assert(first.messages == 1 && expected == 2 && buffer.contains(3));
    assert(buffer.insert(4, payload.data(), 2) == Buffer::InsertResult::Inserted);
    assert(buffer.insert(2, payload.data(), 2) == Buffer::InsertResult::Inserted);
    const auto rest = buffer.drain_contiguous(
        expected, [](std::uint64_t, const std::uint8_t*, std::uint16_t) {
            return true;
        });
    assert(rest.messages == 3 && expected == 5 && buffer.size() == 0);
}

void test_metadata_survives_reordering_compaction_and_duplicate() {
    Buffer buffer({4, 6});
    const std::array<std::uint8_t, 2> payload{{7, 8}};
    assert(buffer.insert(1, payload.data(), 2, 101) ==
           Buffer::InsertResult::Inserted);
    assert(buffer.insert(3, payload.data(), 2, 303) ==
           Buffer::InsertResult::Inserted);
    assert(buffer.insert(3, payload.data(), 2, 999) ==
           Buffer::InsertResult::Duplicate);

    std::uint64_t expected = 1;
    std::vector<std::uint64_t> metadata;
    const auto first = buffer.drain_contiguous(
        expected,
        [&](std::uint64_t, const std::uint8_t*, std::uint16_t,
            std::optional<std::uint64_t> value) {
            assert(value.has_value());
            metadata.push_back(*value);
            return true;
        });
    assert(first.messages == 1 && expected == 2);

    // The first drain compacts sequence 3. Filling the arena again proves its
    // descriptor metadata remains attached across both byte relocation and
    // out-of-order insertion.
    assert(buffer.insert(4, payload.data(), 2, 404) ==
           Buffer::InsertResult::Inserted);
    assert(buffer.insert(2, payload.data(), 2, 202) ==
           Buffer::InsertResult::Inserted);
    const auto rest = buffer.drain_contiguous(
        expected,
        [&](std::uint64_t, const std::uint8_t*, std::uint16_t,
            std::optional<std::uint64_t> value) {
            assert(value.has_value());
            metadata.push_back(*value);
            return true;
        });
    assert(rest.messages == 3 && expected == 5);
    assert((metadata == std::vector<std::uint64_t>{101, 202, 303, 404}));
}

void test_maximum_sequence_exhaustion() {
    Buffer buffer({1, 1});
    const std::uint8_t byte = 9;
    constexpr std::uint64_t maximum = ~std::uint64_t{0};
    assert(buffer.insert(maximum, &byte, 1) == Buffer::InsertResult::Inserted);
    std::uint64_t expected = maximum;
    const auto result = buffer.drain_contiguous(
        expected, [](std::uint64_t, const std::uint8_t*, std::uint16_t) {
            return true;
        });
    assert(result.messages == 1 && result.sequence_exhausted);
    assert(expected == maximum && buffer.size() == 0);
}

}  // namespace

int main() {
    test_out_of_order_insert_and_contiguous_drain();
    test_duplicate_and_conflicting_duplicate();
    test_capacity_and_invalid_payload();
    test_delivery_rejection_retains_message();
    test_compaction_reuses_consumed_bytes();
    test_metadata_survives_reordering_compaction_and_duplicate();
    test_maximum_sequence_exhaustion();
    return 0;
}
