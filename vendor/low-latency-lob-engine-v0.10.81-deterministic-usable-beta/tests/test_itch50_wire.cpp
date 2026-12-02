#include <array>
#include <cassert>
#include <cstdint>
#include <iostream>

#include "adapters/nasdaq/Itch50Schema.h"
#include "wire/BigEndianReader.h"

namespace {

using namespace lob::adapters::nasdaq::itch50;
using lob::wire::Bytes;

constexpr std::array<std::uint8_t, 12> system_event{{
    'S', 0x12, 0x34, 0xab, 0xcd, 0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 'O'}};

static_assert(lob::wire::read_u8(Bytes{system_event}, 0) == 'S');
static_assert(lob::wire::read_u16(Bytes{system_event}, 1) == 0x1234U);
static_assert(lob::wire::read_u16(Bytes{system_event}, 3) == 0xabcdU);
static_assert(lob::wire::read_u48(Bytes{system_event}, 5) == 0x0123456789abULL);
static_assert(!lob::wire::read_u48(Bytes{system_event}, 7).has_value());
static_assert(!lob::wire::read_unsigned(Bytes{system_event}, 0, 0).has_value());
static_assert(!lob::wire::read_unsigned(Bytes{system_event}, 0, 9).has_value());

void test_exact_inventory_and_lengths() {
    constexpr std::array<std::pair<char, std::uint16_t>, 23> expected{{
        {'S', 12}, {'R', 39}, {'H', 25}, {'Y', 20}, {'L', 26}, {'V', 35},
        {'W', 12}, {'K', 28}, {'J', 35}, {'h', 21}, {'A', 36}, {'F', 40},
        {'E', 31}, {'C', 36}, {'X', 23}, {'D', 19}, {'U', 35}, {'P', 44},
        {'Q', 40}, {'B', 19}, {'I', 50}, {'N', 20}, {'O', 48},
    }};

    for (const auto& [type, length] : expected) {
        const auto* definition = find_message(type);
        assert(definition != nullptr);
        assert(definition->length == length);
        assert(definition->length >= CommonHeader::size);
    }
    assert(find_message('Z') == nullptr);
}

void test_width_boundaries_and_unaligned_reads() {
    constexpr std::array<std::uint8_t, 18> values{{
        0xff, 0x00, 0x01, 0x23, 0x45, 0x67, 0x89, 0xab,
        0xcd, 0xef, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff}};
    const Bytes bytes{values};

    assert(lob::wire::read_u32(bytes, 2) == 0x01234567U);
    assert(lob::wire::read_u48(bytes, 4) == 0x456789abcdefULL);
    assert(lob::wire::read_u64(bytes, 10) == UINT64_MAX);
    assert(!lob::wire::read_u64(bytes, 11).has_value());
    assert(lob::wire::read_bytes(bytes, 2, 16)->size() == 16);
    assert(!lob::wire::read_bytes(bytes, 3, 16).has_value());
}

void test_common_header_offsets() {
    const Bytes bytes{system_event};
    assert(lob::wire::read_u8(bytes, CommonHeader::message_type_offset) == 'S');
    assert(lob::wire::read_u16(bytes, CommonHeader::stock_locate_offset) == 0x1234U);
    assert(lob::wire::read_u16(bytes, CommonHeader::tracking_number_offset) == 0xabcdU);
    assert(lob::wire::read_u48(bytes, CommonHeader::timestamp_offset) ==
           0x0123456789abULL);
}

}  // namespace

int main() {
    test_exact_inventory_and_lengths();
    test_width_boundaries_and_unaligned_reads();
    test_common_header_offsets();
    std::cout << "ITCH 5.0 wire foundation tests passed\n";
    return 0;
}
