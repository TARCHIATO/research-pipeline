#include <array>
#include <cassert>
#include <cstdint>
#include <iostream>
#include <limits>
#include <span>
#include <vector>

#include "net/EthernetIpUdp.h"
#include "net/MoldUdp64.h"
#include "sim/PacketEncoder.h"

namespace {

lob::sim::EthernetIpv4UdpConfig network_config(std::uint8_t vlan_count = 0) {
    return {{0x02, 0, 0, 0, 0, 1},
            {0x01, 0, 0x5e, 1, 1, 1},
            {10, 0, 0, 1}, {239, 1, 1, 1},
            30'000, 30'001, 0x1234, 32, {100, 200}, vlan_count};
}

void test_complete_packet_round_trip() {
    const std::array<std::uint8_t, 12> first{{
        'S', 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 'O'}};
    const std::array<std::uint8_t, 3> second{{'Z', 1, 2}};
    const std::array<lob::sim::ByteView, 2> messages{{first, second}};
    const auto mold = lob::sim::encode_mold_data(
        "TESTSESS01", 9, messages);
    assert(mold);

    for (std::uint8_t vlan_count = 0; vlan_count <= 2; ++vlan_count) {
        const auto frame = lob::sim::encode_ethernet_ipv4_udp(
            network_config(vlan_count), mold.bytes);
        assert(frame);
        net::UdpPayloadView udp;
        const auto network = net::extract_udp_payload(
            frame.bytes.data(), static_cast<std::uint32_t>(frame.bytes.size()),
            udp, true);
        assert(network.is_udp());
        assert(udp.vlan_count == vlan_count);
        assert(udp.source_port == 30'000 && udp.destination_port == 30'001);
        assert(udp.source_address[0] == 10 && udp.destination_address[0] == 239);

        net::MoldPacketView packet;
        assert(net::parse_mold_packet(udp.data, udp.length, packet) ==
               net::MoldParseError::None);
        assert(packet.kind == net::MoldPacketKind::Data);
        assert(packet.session == "TESTSESS01");
        assert(packet.first_sequence == 9 && packet.message_count == 2);
        std::size_t count = 0;
        net::for_each_mold_message(packet, [&](const net::MoldMessageView& message) {
            if (count == 0) {
                assert(message.length == first.size() && message.data[0] == 'S');
                assert(message.sequence_number == 9);
            } else {
                assert(message.length == second.size() && message.data[0] == 'Z');
                assert(message.sequence_number == 10);
            }
            ++count;
        });
        assert(count == 2);
    }
}

void test_control_packets() {
    for (const bool end : {false, true}) {
        const auto encoded = lob::sim::encode_mold_control("TESTSESS01", 42, end);
        assert(encoded && encoded.bytes.size() == 20);
        net::MoldPacketView packet;
        assert(net::parse_mold_packet(encoded.bytes.data(), encoded.bytes.size(),
                                     packet) == net::MoldParseError::None);
        assert(packet.kind == (end ? net::MoldPacketKind::EndOfSession
                                   : net::MoldPacketKind::Heartbeat));
        assert(packet.first_sequence == 42);
    }
}

void test_rejections_are_bounded() {
    const std::array<std::uint8_t, 1> byte{{1}};
    const std::array<lob::sim::ByteView, 1> one{{byte}};
    assert(lob::sim::encode_mold_data("SHORT", 1, one).error ==
           lob::sim::EncodeError::InvalidSession);
    assert(lob::sim::encode_mold_data("TESTSESS01", 1, {}).error ==
           lob::sim::EncodeError::TooManyMessages);
    assert(lob::sim::encode_mold_data(
        "TESTSESS01", std::numeric_limits<std::uint64_t>::max(),
        std::array<lob::sim::ByteView, 2>{{byte, byte}}).error ==
        lob::sim::EncodeError::SequenceOverflow);

    std::vector<std::uint8_t> oversized(65'508);
    assert(lob::sim::encode_ethernet_ipv4_udp(
        network_config(), oversized).error == lob::sim::EncodeError::PayloadTooLarge);
    auto invalid_vlan = network_config();
    invalid_vlan.vlan_count = 3;
    assert(lob::sim::encode_ethernet_ipv4_udp(invalid_vlan, byte).error ==
           lob::sim::EncodeError::InvalidVlanStack);
    auto invalid_endpoint = network_config();
    invalid_endpoint.source_port = 0;
    assert(lob::sim::encode_ethernet_ipv4_udp(invalid_endpoint, byte).error ==
           lob::sim::EncodeError::InvalidEndpoint);
    auto invalid_ttl = network_config();
    invalid_ttl.ttl = 0;
    assert(lob::sim::encode_ethernet_ipv4_udp(invalid_ttl, byte).error ==
           lob::sim::EncodeError::InvalidTtl);
}

void test_ipv4_maximum_boundary() {
    std::vector<std::uint8_t> largest_message(65'485, 0x5a);
    std::array<lob::sim::ByteView, 1> messages{{largest_message}};
    const auto maximum_mold = lob::sim::encode_mold_data(
        "TESTSESS01", 1, messages);
    assert(maximum_mold && maximum_mold.bytes.size() == 65'507);
    const auto maximum_frame = lob::sim::encode_ethernet_ipv4_udp(
        network_config(), maximum_mold.bytes);
    assert(maximum_frame && maximum_frame.bytes.size() == 14 + 65'535);

    largest_message.push_back(0x5a);
    messages[0] = largest_message;
    assert(lob::sim::encode_mold_data("TESTSESS01", 1, messages).error ==
           lob::sim::EncodeError::PayloadTooLarge);
}

}  // namespace

int main() {
    test_complete_packet_round_trip();
    test_control_packets();
    test_rejections_are_bounded();
    test_ipv4_maximum_boundary();
    std::cout << "Complete-packet encoder tests passed\n";
    return 0;
}
