#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "core/MethodTrace.h"
#include "wire/BigEndianReader.h"

namespace net {

inline constexpr std::uint16_t ethertype_ipv4 = 0x0800;
inline constexpr std::uint16_t ethertype_ipv6 = 0x86dd;
inline constexpr std::uint16_t ethertype_vlan = 0x8100;
inline constexpr std::uint16_t ethertype_qinq = 0x88a8;
inline constexpr std::uint8_t ip_protocol_udp = 17;
inline constexpr std::uint8_t ipv6_hop_options = 0;
inline constexpr std::uint8_t ipv6_routing = 43;
inline constexpr std::uint8_t ipv6_fragment = 44;
inline constexpr std::uint8_t ipv6_no_next_header = 59;
inline constexpr std::uint8_t ipv6_destination_options = 60;

enum class FrameDisposition : std::uint8_t { Udp, Filtered, Malformed };

enum class FrameParseError : std::uint8_t {
    None,
    NullFrame,
    TruncatedEthernet,
    TruncatedVlan,
    TooManyVlanTags,
    UnsupportedEtherType,
    TruncatedIpHeader,
    InvalidIpVersion,
    InvalidIpHeaderLength,
    InvalidIpTotalLength,
    InvalidIpv4Checksum,
    UnsupportedFragment,
    ExtensionChainTooLong,
    NonUdpProtocol,
    TruncatedUdpHeader,
    InvalidUdpLength,
    InvalidUdpChecksum,
};

[[nodiscard]] inline std::uint32_t checksum_sum(
    const std::uint8_t* data,
    std::size_t length,
    std::uint32_t sum = 0) noexcept {
    while (length >= 2) {
        sum += static_cast<std::uint32_t>(data[0]) << 8U | data[1];
        data += 2;
        length -= 2;
    }
    if (length != 0) sum += static_cast<std::uint32_t>(data[0]) << 8U;
    return sum;
}

[[nodiscard]] constexpr std::uint16_t checksum_fold(
    std::uint32_t sum) noexcept {
    while ((sum >> 16U) != 0) sum = (sum & 0xffffU) + (sum >> 16U);
    return static_cast<std::uint16_t>(sum);
}

[[nodiscard]] inline std::uint16_t internet_checksum(
    const std::uint8_t* data,
    std::size_t length,
    std::uint32_t initial_sum = 0) noexcept {
    return static_cast<std::uint16_t>(~checksum_fold(
        checksum_sum(data, length, initial_sum)));
}

struct FrameParseResult final {
    FrameDisposition disposition;
    FrameParseError error;

    [[nodiscard]] constexpr bool is_udp() const noexcept {
        return disposition == FrameDisposition::Udp;
    }
};

struct UdpPayloadView final {
    const std::uint8_t* data = nullptr;
    std::uint32_t length = 0;
    std::uint16_t source_port = 0;
    std::uint16_t destination_port = 0;
    std::uint8_t ip_version = 0;
    std::uint8_t address_size = 0;
    std::uint8_t vlan_count = 0;
    std::array<std::uint16_t, 2> vlan_tci{};
    std::array<std::uint8_t, 16> source_address{};
    std::array<std::uint8_t, 16> destination_address{};
};

[[nodiscard]] constexpr bool is_ipv6_extension(std::uint8_t protocol) noexcept {
    return protocol == ipv6_hop_options || protocol == ipv6_routing ||
           protocol == ipv6_fragment || protocol == ipv6_destination_options;
}

[[nodiscard]] inline FrameParseResult extract_udp_payload(
    const std::uint8_t* frame,
    std::uint32_t frame_length,
    UdpPayloadView& output,
    bool validate_checksums = false) noexcept {
    METHOD_TRACE("net::extract_udp_payload");
    output = {};
    if (frame == nullptr) {
        return {FrameDisposition::Malformed, FrameParseError::NullFrame};
    }
    const lob::wire::Bytes bytes{frame, frame_length};
    if (!lob::wire::contains(bytes, 0, 14)) {
        return {FrameDisposition::Malformed, FrameParseError::TruncatedEthernet};
    }

    std::uint16_t ethertype = *lob::wire::read_u16(bytes, 12);
    std::size_t offset = 14;
    while (ethertype == ethertype_vlan || ethertype == ethertype_qinq) {
        if (output.vlan_count == output.vlan_tci.size()) {
            return {FrameDisposition::Malformed, FrameParseError::TooManyVlanTags};
        }
        if (!lob::wire::contains(bytes, offset, 4)) {
            return {FrameDisposition::Malformed, FrameParseError::TruncatedVlan};
        }
        output.vlan_tci[output.vlan_count++] =
            *lob::wire::read_u16(bytes, offset);
        ethertype = *lob::wire::read_u16(bytes, offset + 2);
        offset += 4;
    }

    std::size_t ip_end = 0;
    std::size_t udp_offset = 0;
    std::size_t ip_offset = offset;
    if (ethertype == ethertype_ipv4) {
        if (!lob::wire::contains(bytes, offset, 20)) {
            return {FrameDisposition::Malformed, FrameParseError::TruncatedIpHeader};
        }
        if ((frame[offset] >> 4U) != 4) {
            return {FrameDisposition::Malformed, FrameParseError::InvalidIpVersion};
        }
        const std::size_t header_length = (frame[offset] & 0x0fU) * 4U;
        if (header_length < 20 || !lob::wire::contains(bytes, offset, header_length)) {
            return {FrameDisposition::Malformed,
                    FrameParseError::InvalidIpHeaderLength};
        }
        const std::uint16_t total_length = *lob::wire::read_u16(bytes, offset + 2);
        if (total_length < header_length ||
            !lob::wire::contains(bytes, offset, total_length)) {
            return {FrameDisposition::Malformed,
                    FrameParseError::InvalidIpTotalLength};
        }
        const std::uint16_t fragment = *lob::wire::read_u16(bytes, offset + 6);
        if ((fragment & 0x3fffU) != 0) {
            return {FrameDisposition::Filtered,
                    FrameParseError::UnsupportedFragment};
        }
        if ((fragment & 0x8000U) != 0) {
            return {FrameDisposition::Malformed,
                    FrameParseError::InvalidIpHeaderLength};
        }
        if (validate_checksums &&
            internet_checksum(frame + offset, header_length) != 0) {
            return {FrameDisposition::Malformed,
                    FrameParseError::InvalidIpv4Checksum};
        }
        if (frame[offset + 9] != ip_protocol_udp) {
            return {FrameDisposition::Filtered, FrameParseError::NonUdpProtocol};
        }
        output.ip_version = 4;
        output.address_size = 4;
        for (std::size_t index = 0; index < 4; ++index) {
            output.source_address[index] = frame[offset + 12 + index];
            output.destination_address[index] = frame[offset + 16 + index];
        }
        udp_offset = offset + header_length;
        ip_end = offset + total_length;
    } else if (ethertype == ethertype_ipv6) {
        if (!lob::wire::contains(bytes, offset, 40)) {
            return {FrameDisposition::Malformed, FrameParseError::TruncatedIpHeader};
        }
        if ((frame[offset] >> 4U) != 6) {
            return {FrameDisposition::Malformed, FrameParseError::InvalidIpVersion};
        }
        const std::uint16_t payload_length = *lob::wire::read_u16(bytes, offset + 4);
        if (payload_length == 0 ||
            !lob::wire::contains(bytes, offset + 40, payload_length)) {
            return {FrameDisposition::Malformed,
                    FrameParseError::InvalidIpTotalLength};
        }
        output.ip_version = 6;
        output.address_size = 16;
        for (std::size_t index = 0; index < 16; ++index) {
            output.source_address[index] = frame[offset + 8 + index];
            output.destination_address[index] = frame[offset + 24 + index];
        }
        ip_end = offset + 40 + payload_length;
        std::size_t cursor = offset + 40;
        std::uint8_t next_header = frame[offset + 6];
        std::uint8_t extensions = 0;
        while (is_ipv6_extension(next_header)) {
            if (++extensions > 8) {
                return {FrameDisposition::Malformed,
                        FrameParseError::ExtensionChainTooLong};
            }
            if (next_header == ipv6_fragment) {
                return {FrameDisposition::Filtered,
                        FrameParseError::UnsupportedFragment};
            }
            if (cursor > ip_end || 2 > ip_end - cursor) {
                return {FrameDisposition::Malformed,
                        FrameParseError::InvalidIpHeaderLength};
            }
            const std::size_t extension_length =
                (static_cast<std::size_t>(frame[cursor + 1]) + 1U) * 8U;
            if (extension_length > ip_end - cursor) {
                return {FrameDisposition::Malformed,
                        FrameParseError::InvalidIpHeaderLength};
            }
            next_header = frame[cursor];
            cursor += extension_length;
        }
        if (next_header != ip_protocol_udp) {
            return {FrameDisposition::Filtered,
                    FrameParseError::NonUdpProtocol};
        }
        udp_offset = cursor;
    } else {
        return {FrameDisposition::Filtered,
                FrameParseError::UnsupportedEtherType};
    }

    if (udp_offset > ip_end || 8 > ip_end - udp_offset) {
        return {FrameDisposition::Malformed, FrameParseError::TruncatedUdpHeader};
    }
    const std::uint16_t udp_length = *lob::wire::read_u16(bytes, udp_offset + 4);
    if (udp_length < 8 || udp_length != ip_end - udp_offset) {
        return {FrameDisposition::Malformed, FrameParseError::InvalidUdpLength};
    }
    output.source_port = *lob::wire::read_u16(bytes, udp_offset);
    output.destination_port = *lob::wire::read_u16(bytes, udp_offset + 2);
    output.data = frame + udp_offset + 8;
    output.length = udp_length - 8U;
    if (validate_checksums) {
        const std::uint16_t wire_checksum =
            *lob::wire::read_u16(bytes, udp_offset + 6);
        if (output.ip_version == 6 && wire_checksum == 0) {
            return {FrameDisposition::Malformed,
                    FrameParseError::InvalidUdpChecksum};
        }
        if (wire_checksum != 0) {
            std::uint32_t pseudo_sum = 0;
            if (output.ip_version == 4) {
                pseudo_sum = checksum_sum(frame + ip_offset + 12, 8);
                pseudo_sum += ip_protocol_udp;
                pseudo_sum += udp_length;
            } else {
                pseudo_sum = checksum_sum(frame + ip_offset + 8, 32);
                pseudo_sum += udp_length;
                pseudo_sum += ip_protocol_udp;
            }
            if (internet_checksum(frame + udp_offset, udp_length, pseudo_sum) != 0) {
                return {FrameDisposition::Malformed,
                        FrameParseError::InvalidUdpChecksum};
            }
        }
    }
    return {FrameDisposition::Udp, FrameParseError::None};
}

}  // namespace net
