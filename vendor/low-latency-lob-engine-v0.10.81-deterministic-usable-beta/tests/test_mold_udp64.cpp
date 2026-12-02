#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <string_view>
#include <utility>
#include <vector>

#include "net/MoldUdp64.h"
#include "wire/BigEndianReader.h"

namespace {

constexpr std::string_view session{"SESSION001"};

std::vector<std::uint8_t> header(
    std::uint64_t sequence, std::uint16_t count) {
    std::vector<std::uint8_t> packet(net::mold_header_size);
    std::memcpy(packet.data(), session.data(), session.size());
    assert(lob::wire::write_u64(packet, net::mold_sequence_offset, sequence));
    assert(lob::wire::write_u16(packet, net::mold_count_offset, count));
    return packet;
}

void append_message(
    std::vector<std::uint8_t>& packet,
    std::initializer_list<std::uint8_t> message) {
    const auto offset = packet.size();
    packet.resize(offset + 2 + message.size());
    assert(lob::wire::write_u16(
        packet, offset, static_cast<std::uint16_t>(message.size())));
    std::size_t index = offset + 2;
    for (const auto byte : message) packet[index++] = byte;
}

void test_valid_data_packet() {
    auto packet = header(100, 3);
    append_message(packet, {'A', 1});
    append_message(packet, {});
    append_message(packet, {'B'});

    net::MoldPacketView view;
    assert(net::parse_mold_packet(packet.data(), packet.size(), view) ==
           net::MoldParseError::None);
    assert(view.kind == net::MoldPacketKind::Data);
    assert(view.session == session);
    assert(view.first_sequence == 100 && view.message_count == 3);

    std::array<std::uint16_t, 3> lengths{};
    std::array<std::uint64_t, 3> sequences{};
    std::size_t count = 0;
    net::for_each_mold_message(view, [&](const net::MoldMessageView& message) {
        lengths[count] = message.length;
        sequences[count] = message.sequence_number;
        if (count == 0) assert(message.data[0] == 'A' && message.data[1] == 1);
        if (count == 2) assert(message.data[0] == 'B');
        ++count;
    });
    assert(count == 3);
    assert((lengths == std::array<std::uint16_t, 3>{2, 0, 1}));
    assert((sequences == std::array<std::uint64_t, 3>{100, 101, 102}));
}

void test_control_packets() {
    for (const auto [wire_count, expected_kind] : std::array{
             std::pair{net::mold_heartbeat_count,
                       net::MoldPacketKind::Heartbeat},
             std::pair{net::mold_end_of_session_count,
                       net::MoldPacketKind::EndOfSession}}) {
        const auto packet = header(500, wire_count);
        net::MoldPacketView view;
        assert(net::parse_mold_packet(packet.data(), packet.size(), view) ==
               net::MoldParseError::None);
        assert(view.kind == expected_kind && view.first_sequence == 500);
        bool called = false;
        net::for_each_mold_message(view,
            [&](const net::MoldMessageView&) { called = true; });
        assert(!called);
    }
}

void test_malformed_packets_are_atomic() {
    net::MoldPacketView view;
    assert(net::parse_mold_packet(nullptr, 0, view) ==
           net::MoldParseError::NullPayload);
    auto packet = header(1, 1);
    assert(net::parse_mold_packet(packet.data(), net::mold_header_size - 1, view) ==
           net::MoldParseError::TruncatedHeader);
    assert(net::parse_mold_packet(packet.data(), packet.size(), view) ==
           net::MoldParseError::TruncatedLength);

    packet = header(1, 1);
    packet.push_back(0); packet.push_back(5); packet.push_back('A');
    assert(net::parse_mold_packet(packet.data(), packet.size(), view) ==
           net::MoldParseError::TruncatedMessage);

    packet = header(1, 1);
    append_message(packet, {'A'});
    packet.push_back(0);
    assert(net::parse_mold_packet(packet.data(), packet.size(), view) ==
           net::MoldParseError::UnexpectedTrailingBytes);

    packet = header(1, net::mold_heartbeat_count);
    packet.push_back(0);
    assert(net::parse_mold_packet(packet.data(), packet.size(), view) ==
           net::MoldParseError::UnexpectedTrailingBytes);

    packet = header(std::numeric_limits<std::uint64_t>::max(), 2);
    assert(net::parse_mold_packet(packet.data(), packet.size(), view) ==
           net::MoldParseError::SequenceOverflow);

    packet = header(20, 2);
    append_message(packet, {'A'});
    packet.push_back(0); packet.push_back(3); packet.push_back('B');
    std::size_t callbacks = 0;
    assert(!net::for_each_mold_message(packet.data(), packet.size(),
        [&](const net::MoldMessageView&) { ++callbacks; }));
    assert(callbacks == 0);
}

void test_request_encoding_and_writers() {
    constexpr auto max48 = (std::uint64_t{1} << 48U) - 1U;
    std::array<std::uint8_t, 8> bytes{};
    assert(lob::wire::write_u48(bytes, 1, max48));
    assert(!lob::wire::write_unsigned(bytes, 0, 6, max48 + 1));

    const auto request = net::make_mold_request(session, 0x0102'0304'0506'0708ULL,
                                                 25);
    assert(request.has_value());
    assert(std::memcmp(request->data(), session.data(), session.size()) == 0);
    const lob::wire::Bytes request_bytes{*request};
    assert(lob::wire::read_u64(request_bytes, net::mold_sequence_offset) ==
           0x0102'0304'0506'0708ULL);
    assert(lob::wire::read_u16(request_bytes, net::mold_count_offset) == 25);
    assert(net::make_mold_request(session, 1, 0) == std::nullopt);
    assert(net::make_mold_request("SHORT", 1, 1) == std::nullopt);
    assert(net::make_mold_request(session, 1, 0xffff).has_value());
}

}  // namespace

int main() {
    test_valid_data_packet();
    test_control_packets();
    test_malformed_packets_are_atomic();
    test_request_encoding_and_writers();
    std::cout << "MoldUDP64 framing tests passed\n";
    return 0;
}
