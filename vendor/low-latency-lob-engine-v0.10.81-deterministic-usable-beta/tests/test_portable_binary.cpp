#include <array>
#include <cassert>
#include <cstdint>
#include <iostream>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "core/PortableBinary.h"

namespace {

using core::portable::BinaryReader;
using core::portable::BinaryWriter;
using core::portable::DecodeError;
using namespace lob::domain;

SourceContext complete_context() {
    const auto session = SessionId::from_text("PORTABLE01");
    assert(session);
    return {{FeedId{0x1234}, ChannelId{0xabcd}, *session,
             TradingDay{0x89abcdef}},
            FeedSequence{0x0123456789abcdef},
            ExchangeTimestamp{99}, CaptureTimestamp{100},
            ReceiveTimestamp{101}, VenueInstrumentId{102},
            VenueTrackingNumber{103}};
}

void test_canonical_little_endian_encoding() {
    BinaryWriter writer;
    writer.u8(0xaa);
    writer.u16(0x1234);
    writer.u32(0x89abcdef);
    writer.u64(UINT64_C(0x0123456789abcdef));
    writer.i64(-2);
    writer.boolean(true);
    writer.boolean(false);

    const std::vector<std::uint8_t> expected{
        0xaa, 0x34, 0x12, 0xef, 0xcd, 0xab, 0x89,
        0xef, 0xcd, 0xab, 0x89, 0x67, 0x45, 0x23, 0x01,
        0xfe, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 1, 0};
    assert(writer.bytes() == expected);

    BinaryReader reader{writer.bytes()};
    std::uint8_t u8 = 0;
    std::uint16_t u16 = 0;
    std::uint32_t u32 = 0;
    std::uint64_t u64 = 0;
    std::int64_t i64 = 0;
    bool yes = false;
    bool no = true;
    assert(reader.u8(u8) && reader.u16(u16) && reader.u32(u32) &&
           reader.u64(u64) && reader.i64(i64) && reader.boolean(yes) &&
           reader.boolean(no) && reader.finish());
    assert(u8 == 0xaa && u16 == 0x1234 && u32 == 0x89abcdef);
    assert(u64 == UINT64_C(0x0123456789abcdef) && i64 == -2 && yes && !no);
}

void test_domain_types_round_trip_without_padding() {
    const auto text = *BoundedText<8>::from(std::string_view{"AB\0CD", 5});
    const auto value_price = *Price::from(-1'234'567, 8);
    const auto source = complete_context();

    BinaryWriter writer;
    writer.text(text);
    writer.price(value_price);
    writer.source_context(source);

    BoundedText<8> decoded_text;
    Price decoded_price;
    SourceContext decoded_context{};
    BinaryReader reader{writer.bytes()};
    assert(reader.text(decoded_text));
    assert(reader.price(decoded_price));
    assert(reader.source_context(decoded_context));
    assert(reader.finish());
    assert(decoded_text == text);
    assert(decoded_price == value_price);
    assert(decoded_context == source);
}

void test_every_truncated_context_prefix_is_rejected() {
    BinaryWriter writer;
    writer.source_context(complete_context());
    for (std::size_t size = 0; size < writer.bytes().size(); ++size) {
        BinaryReader reader{std::span<const std::uint8_t>{
            writer.bytes().data(), size}};
        SourceContext decoded{};
        assert(!reader.source_context(decoded));
        assert(reader.error() == DecodeError::Truncated);
    }
    BinaryReader complete{writer.bytes()};
    SourceContext decoded{};
    assert(complete.source_context(decoded) && complete.finish());
}

void test_invalid_values_and_trailing_bytes_fail_closed() {
    {
        const std::array<std::uint8_t, 1> bytes{2};
        BinaryReader reader{bytes};
        bool value = false;
        std::uint8_t ignored = 0;
        assert(!reader.boolean(value));
        assert(reader.error() == DecodeError::InvalidBoolean);
        assert(!reader.u8(ignored));
        assert(reader.error() == DecodeError::InvalidBoolean);
    }
    {
        const std::array<std::uint8_t, 10> bytes{9};
        BinaryReader reader{bytes};
        BoundedText<8> value;
        assert(!reader.text(value));
        assert(reader.error() == DecodeError::InvalidText);
    }
    {
        BinaryWriter writer;
        writer.i64(1);
        writer.u8(Price::maximum_scale + 1);
        BinaryReader reader{writer.bytes()};
        Price value;
        assert(!reader.price(value));
        assert(reader.error() == DecodeError::InvalidPrice);
    }
    {
        const std::array<std::uint8_t, 2> bytes{1, 2};
        BinaryReader reader{bytes};
        std::uint8_t value = 0;
        assert(reader.u8(value) && !reader.finish());
        assert(reader.error() == DecodeError::TrailingBytes);
        assert(reader.consumed() == 1 && reader.remaining() == 1);
    }
}

void test_absent_optional_context_fields_round_trip() {
    auto source = complete_context();
    source.capture_timestamp.reset();
    source.receive_timestamp.reset();
    source.venue_instrument_id.reset();
    source.tracking_number.reset();
    BinaryWriter writer;
    writer.source_context(source);
    SourceContext decoded{};
    BinaryReader reader{writer.bytes()};
    assert(reader.source_context(decoded) && reader.finish());
    assert(decoded == source);
}

}  // namespace

int main() {
    test_canonical_little_endian_encoding();
    test_domain_types_round_trip_without_padding();
    test_every_truncated_context_prefix_is_rejected();
    test_invalid_values_and_trailing_bytes_fail_closed();
    test_absent_optional_context_fields_round_trip();
    std::cout << "Portable binary codec tests passed\n";
    return 0;
}
