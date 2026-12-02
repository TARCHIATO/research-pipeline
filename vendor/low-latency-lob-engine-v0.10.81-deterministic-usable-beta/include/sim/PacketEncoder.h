#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace lob::sim {

using Bytes = std::vector<std::uint8_t>;
using ByteView = std::span<const std::uint8_t>;

enum class EncodeError : std::uint8_t {
    None,
    InvalidSession,
    TooManyMessages,
    MessageTooLarge,
    SequenceOverflow,
    PayloadTooLarge,
    InvalidVlanStack,
    InvalidEndpoint,
    InvalidTtl,
    InvalidField,
};

struct EncodeResult final {
    Bytes bytes;
    EncodeError error = EncodeError::None;

    [[nodiscard]] explicit operator bool() const noexcept {
        return error == EncodeError::None;
    }
};

struct EthernetIpv4UdpConfig final {
    std::array<std::uint8_t, 6> source_mac{};
    std::array<std::uint8_t, 6> destination_mac{};
    std::array<std::uint8_t, 4> source_address{};
    std::array<std::uint8_t, 4> destination_address{};
    std::uint16_t source_port = 0;
    std::uint16_t destination_port = 0;
    std::uint16_t identification = 0;
    std::uint8_t ttl = 64;
    std::array<std::uint16_t, 2> vlan_tci{};
    std::uint8_t vlan_count = 0;
};

// Encodes one MoldUDP64 downstream data packet. Input message views only need
// to remain valid for the duration of this call; the result owns all bytes.
[[nodiscard]] EncodeResult encode_mold_data(
    std::string_view session,
    std::uint64_t first_sequence,
    std::span<const ByteView> messages);

// A zero message count is a heartbeat; 0xffff is end-of-session.
[[nodiscard]] EncodeResult encode_mold_control(
    std::string_view session,
    std::uint64_t next_sequence,
    bool end_of_session);

// Wraps an immutable UDP payload in Ethernet, zero to two VLAN tags, IPv4 and
// UDP. Both IPv4 and UDP checksums are always emitted and valid.
[[nodiscard]] EncodeResult encode_ethernet_ipv4_udp(
    const EthernetIpv4UdpConfig& config,
    ByteView payload);

}  // namespace lob::sim
