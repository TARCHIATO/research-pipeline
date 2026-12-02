#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <vector>

#include "net/EthernetIpUdp.h"
#include "wire/BigEndianWriter.h"

namespace {

void write16(std::vector<std::uint8_t>& bytes, std::size_t offset,
             std::uint16_t value) {
    assert(lob::wire::write_u16(bytes, offset, value));
}

std::vector<std::uint8_t> ipv4_frame(
    const std::vector<std::uint8_t>& payload,
    std::uint8_t vlan_count = 0,
    std::uint8_t ihl_words = 5,
    std::uint8_t protocol = net::ip_protocol_udp,
    std::uint16_t fragment = 0) {
    const std::size_t ethernet_size = 14 + vlan_count * 4U;
    const std::size_t ip_size = ihl_words * 4U;
    std::vector<std::uint8_t> frame(
        ethernet_size + ip_size + 8 + payload.size());
    for (std::size_t index = 0; index < 12; ++index) frame[index] = index + 1;
    write16(frame, 12, vlan_count == 0 ? net::ethertype_ipv4
                                       : net::ethertype_vlan);
    std::size_t cursor = 14;
    for (std::uint8_t index = 0; index < vlan_count; ++index) {
        write16(frame, cursor, index + 1);
        write16(frame, cursor + 2,
                index + 1 == vlan_count ? net::ethertype_ipv4
                                        : net::ethertype_qinq);
        cursor += 4;
    }
    frame[cursor] = static_cast<std::uint8_t>(0x40U | ihl_words);
    write16(frame, cursor + 2,
            static_cast<std::uint16_t>(ip_size + 8 + payload.size()));
    write16(frame, cursor + 6, fragment);
    frame[cursor + 8] = 64;
    frame[cursor + 9] = protocol;
    std::memcpy(frame.data() + cursor + 12, "\x0a\x00\x00\x01", 4);
    std::memcpy(frame.data() + cursor + 16, "\xef\x01\x01\x01", 4);
    const std::size_t udp = cursor + ip_size;
    write16(frame, udp, 30'000);
    write16(frame, udp + 2, 30'001);
    write16(frame, udp + 4, static_cast<std::uint16_t>(8 + payload.size()));
    std::memcpy(frame.data() + udp + 8, payload.data(), payload.size());
    write16(frame, cursor + 10,
            net::internet_checksum(frame.data() + cursor, ip_size));
    std::uint32_t pseudo_sum = net::checksum_sum(frame.data() + cursor + 12, 8);
    pseudo_sum += net::ip_protocol_udp;
    pseudo_sum += static_cast<std::uint16_t>(8 + payload.size());
    auto udp_checksum = net::internet_checksum(
        frame.data() + udp, 8 + payload.size(), pseudo_sum);
    if (udp_checksum == 0) udp_checksum = 0xffff;
    write16(frame, udp + 6, udp_checksum);
    return frame;
}

std::vector<std::uint8_t> ipv6_frame(
    const std::vector<std::uint8_t>& payload, bool hop_options = false,
    bool fragment = false) {
    const std::size_t extension_size = hop_options || fragment ? 8 : 0;
    std::vector<std::uint8_t> frame(14 + 40 + extension_size + 8 + payload.size());
    write16(frame, 12, net::ethertype_ipv6);
    const std::size_t ip = 14;
    frame[ip] = 0x60;
    write16(frame, ip + 4,
            static_cast<std::uint16_t>(extension_size + 8 + payload.size()));
    frame[ip + 6] = fragment ? net::ipv6_fragment
                             : hop_options ? net::ipv6_hop_options
                                           : net::ip_protocol_udp;
    frame[ip + 7] = 64;
    for (std::size_t index = 0; index < 16; ++index) {
        frame[ip + 8 + index] = static_cast<std::uint8_t>(index);
        frame[ip + 24 + index] = static_cast<std::uint8_t>(index + 16);
    }
    std::size_t udp = ip + 40;
    if (extension_size != 0) {
        frame[udp] = net::ip_protocol_udp;
        frame[udp + 1] = 0;
        udp += extension_size;
    }
    write16(frame, udp, 40'000);
    write16(frame, udp + 2, 40'001);
    write16(frame, udp + 4, static_cast<std::uint16_t>(8 + payload.size()));
    std::memcpy(frame.data() + udp + 8, payload.data(), payload.size());
    std::uint32_t pseudo_sum = net::checksum_sum(frame.data() + ip + 8, 32);
    pseudo_sum += static_cast<std::uint16_t>(8 + payload.size());
    pseudo_sum += net::ip_protocol_udp;
    auto udp_checksum = net::internet_checksum(
        frame.data() + udp, 8 + payload.size(), pseudo_sum);
    if (udp_checksum == 0) udp_checksum = 0xffff;
    write16(frame, udp + 6, udp_checksum);
    return frame;
}

void test_ipv4_vlan_and_options() {
    for (const auto vlans : {0U, 1U, 2U}) {
        const auto frame = ipv4_frame({1, 2, 3}, vlans, vlans == 2 ? 6 : 5);
        net::UdpPayloadView udp;
        const auto result = net::extract_udp_payload(
            frame.data(), frame.size(), udp, true);
        assert(result.is_udp());
        assert(udp.ip_version == 4 && udp.address_size == 4);
        assert(udp.vlan_count == vlans);
        assert(udp.source_port == 30'000 && udp.destination_port == 30'001);
        assert(udp.length == 3 && udp.data[0] == 1 && udp.data[2] == 3);
        assert(udp.source_address[0] == 10 && udp.destination_address[0] == 239);
    }
}

void test_ipv6_and_extensions() {
    for (const bool extension : {false, true}) {
        const auto frame = ipv6_frame({9, 8}, extension);
        net::UdpPayloadView udp;
        const auto result = net::extract_udp_payload(
            frame.data(), frame.size(), udp, true);
        assert(result.is_udp());
        assert(udp.ip_version == 6 && udp.address_size == 16);
        assert(udp.source_port == 40'000 && udp.destination_port == 40'001);
        assert(udp.length == 2 && udp.data[1] == 8);
        assert(udp.source_address[15] == 15 && udp.destination_address[0] == 16);
    }
}

void test_filtered_frames() {
    std::vector<std::uint8_t> arp(14);
    write16(arp, 12, 0x0806);
    net::UdpPayloadView udp;
    auto result = net::extract_udp_payload(arp.data(), arp.size(), udp);
    assert(result.disposition == net::FrameDisposition::Filtered);
    assert(result.error == net::FrameParseError::UnsupportedEtherType);

    auto tcp = ipv4_frame({}, 0, 5, 6);
    result = net::extract_udp_payload(tcp.data(), tcp.size(), udp);
    assert(result.disposition == net::FrameDisposition::Filtered);
    assert(result.error == net::FrameParseError::NonUdpProtocol);

    auto fragment = ipv4_frame({}, 0, 5, net::ip_protocol_udp, 0x2000);
    result = net::extract_udp_payload(fragment.data(), fragment.size(), udp);
    assert(result.disposition == net::FrameDisposition::Filtered);
    assert(result.error == net::FrameParseError::UnsupportedFragment);

    const auto fragment6 = ipv6_frame({}, false, true);
    result = net::extract_udp_payload(fragment6.data(), fragment6.size(), udp);
    assert(result.error == net::FrameParseError::UnsupportedFragment);
}

void test_malformed_frames() {
    net::UdpPayloadView udp;
    assert(net::extract_udp_payload(nullptr, 0, udp).error ==
           net::FrameParseError::NullFrame);
    std::vector<std::uint8_t> short_frame(13);
    assert(net::extract_udp_payload(short_frame.data(), short_frame.size(), udp).error ==
           net::FrameParseError::TruncatedEthernet);

    auto invalid_version = ipv4_frame({1});
    invalid_version[14] = 0x65;
    assert(net::extract_udp_payload(
        invalid_version.data(), invalid_version.size(), udp).error ==
        net::FrameParseError::InvalidIpVersion);

    auto truncated_ip = ipv4_frame({1});
    write16(truncated_ip, 16, 500);
    assert(net::extract_udp_payload(
        truncated_ip.data(), truncated_ip.size(), udp).error ==
        net::FrameParseError::InvalidIpTotalLength);

    auto bad_udp = ipv4_frame({1, 2});
    write16(bad_udp, 14 + 20 + 4, 9);
    assert(net::extract_udp_payload(bad_udp.data(), bad_udp.size(), udp).error ==
           net::FrameParseError::InvalidUdpLength);

    auto three_vlans = ipv4_frame({}, 2);
    write16(three_vlans, 14 + 4 + 2, net::ethertype_vlan);
    assert(net::extract_udp_payload(
        three_vlans.data(), three_vlans.size(), udp).error ==
        net::FrameParseError::TooManyVlanTags);

    auto bad_ip_checksum = ipv4_frame({1});
    bad_ip_checksum[14 + 8] ^= 1;
    assert(net::extract_udp_payload(
        bad_ip_checksum.data(), bad_ip_checksum.size(), udp, true).error ==
        net::FrameParseError::InvalidIpv4Checksum);

    auto bad_udp_checksum = ipv4_frame({1, 2, 3});
    bad_udp_checksum.back() ^= 1;
    assert(net::extract_udp_payload(
        bad_udp_checksum.data(), bad_udp_checksum.size(), udp, true).error ==
        net::FrameParseError::InvalidUdpChecksum);

    auto zero_ipv6_checksum = ipv6_frame({1});
    write16(zero_ipv6_checksum, 14 + 40 + 6, 0);
    assert(net::extract_udp_payload(
        zero_ipv6_checksum.data(), zero_ipv6_checksum.size(), udp, true).error ==
        net::FrameParseError::InvalidUdpChecksum);
}

}  // namespace

int main() {
    test_ipv4_vlan_and_options();
    test_ipv6_and_extensions();
    test_filtered_frames();
    test_malformed_frames();
    std::cout << "Ethernet/VLAN/IP/UDP validation tests passed\n";
    return 0;
}
