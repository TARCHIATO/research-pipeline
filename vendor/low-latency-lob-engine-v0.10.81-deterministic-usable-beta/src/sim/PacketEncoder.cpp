#include "sim/PacketEncoder.h"

#include <algorithm>
#include <limits>

#include "net/EthernetIpUdp.h"
#include "wire/BigEndianWriter.h"

namespace lob::sim {
namespace {

constexpr std::size_t mold_header_size = 20;
constexpr std::size_t ipv4_header_size = 20;
constexpr std::size_t udp_header_size = 8;
constexpr std::size_t ethernet_header_size = 14;
constexpr std::size_t maximum_ipv4_packet_length = 65'535;
constexpr std::size_t maximum_ipv4_udp_payload =
    maximum_ipv4_packet_length - ipv4_header_size - udp_header_size;

bool write16(Bytes& bytes, std::size_t offset, std::uint16_t value) noexcept {
    return lob::wire::write_u16(bytes, offset, value);
}

bool write64(Bytes& bytes, std::size_t offset, std::uint64_t value) noexcept {
    return lob::wire::write_u64(bytes, offset, value);
}

EncodeResult mold_header(std::string_view session,
                         std::uint64_t sequence,
                         std::uint16_t count) {
    if (session.size() != 10) return {{}, EncodeError::InvalidSession};
    Bytes bytes(mold_header_size);
    std::copy(session.begin(), session.end(), bytes.begin());
    (void)write64(bytes, 10, sequence);
    (void)write16(bytes, 18, count);
    return {std::move(bytes), EncodeError::None};
}

}  // namespace

EncodeResult encode_mold_data(std::string_view session,
                              std::uint64_t first_sequence,
                              std::span<const ByteView> messages) {
    constexpr std::size_t maximum_data_messages = 0xfffe;
    if (messages.empty() || messages.size() > maximum_data_messages) {
        return {{}, EncodeError::TooManyMessages};
    }
    if (messages.size() - 1 >
        std::numeric_limits<std::uint64_t>::max() - first_sequence) {
        return {{}, EncodeError::SequenceOverflow};
    }

    std::size_t encoded_size = mold_header_size;
    for (const ByteView message : messages) {
        if (message.size() > std::numeric_limits<std::uint16_t>::max()) {
            return {{}, EncodeError::MessageTooLarge};
        }
        if (message.size() + 2 > maximum_ipv4_udp_payload - encoded_size) {
            return {{}, EncodeError::PayloadTooLarge};
        }
        encoded_size += message.size() + 2;
    }

    auto result = mold_header(session, first_sequence,
        static_cast<std::uint16_t>(messages.size()));
    if (!result) return result;
    result.bytes.resize(encoded_size);
    std::size_t cursor = mold_header_size;
    for (const ByteView message : messages) {
        (void)write16(result.bytes, cursor,
            static_cast<std::uint16_t>(message.size()));
        cursor += 2;
        std::copy(message.begin(), message.end(), result.bytes.begin() + cursor);
        cursor += message.size();
    }
    return result;
}

EncodeResult encode_mold_control(std::string_view session,
                                std::uint64_t next_sequence,
                                bool end_of_session) {
    return mold_header(session, next_sequence,
        end_of_session ? std::uint16_t{0xffff} : std::uint16_t{0});
}

EncodeResult encode_ethernet_ipv4_udp(const EthernetIpv4UdpConfig& config,
                                      ByteView payload) {
    if (config.vlan_count > config.vlan_tci.size()) {
        return {{}, EncodeError::InvalidVlanStack};
    }
    if (config.source_port == 0 || config.destination_port == 0) {
        return {{}, EncodeError::InvalidEndpoint};
    }
    if (config.ttl == 0) return {{}, EncodeError::InvalidTtl};
    if (payload.size() > maximum_ipv4_udp_payload) {
        return {{}, EncodeError::PayloadTooLarge};
    }

    const std::size_t vlan_size = config.vlan_count * 4U;
    const std::size_t udp_length = udp_header_size + payload.size();
    const std::size_t ip_length = ipv4_header_size + udp_length;
    Bytes frame(ethernet_header_size + vlan_size + ip_length);

    std::copy(config.destination_mac.begin(), config.destination_mac.end(),
              frame.begin());
    std::copy(config.source_mac.begin(), config.source_mac.end(),
              frame.begin() + 6);
    (void)write16(frame, 12, config.vlan_count == 0
        ? net::ethertype_ipv4 : net::ethertype_vlan);

    std::size_t ip = ethernet_header_size;
    for (std::uint8_t index = 0; index < config.vlan_count; ++index) {
        (void)write16(frame, ip, config.vlan_tci[index]);
        (void)write16(frame, ip + 2,
            index + 1 == config.vlan_count
                ? net::ethertype_ipv4 : net::ethertype_qinq);
        ip += 4;
    }

    frame[ip] = 0x45;
    frame[ip + 1] = 0;
    (void)write16(frame, ip + 2, static_cast<std::uint16_t>(ip_length));
    (void)write16(frame, ip + 4, config.identification);
    (void)write16(frame, ip + 6, 0x4000);  // Don't Fragment.
    frame[ip + 8] = config.ttl;
    frame[ip + 9] = net::ip_protocol_udp;
    std::copy(config.source_address.begin(), config.source_address.end(),
              frame.begin() + ip + 12);
    std::copy(config.destination_address.begin(), config.destination_address.end(),
              frame.begin() + ip + 16);
    (void)write16(frame, ip + 10,
        net::internet_checksum(frame.data() + ip, ipv4_header_size));

    const std::size_t udp = ip + ipv4_header_size;
    (void)write16(frame, udp, config.source_port);
    (void)write16(frame, udp + 2, config.destination_port);
    (void)write16(frame, udp + 4, static_cast<std::uint16_t>(udp_length));
    std::copy(payload.begin(), payload.end(), frame.begin() + udp + udp_header_size);

    std::uint32_t pseudo_sum = net::checksum_sum(frame.data() + ip + 12, 8);
    pseudo_sum += net::ip_protocol_udp;
    pseudo_sum += static_cast<std::uint16_t>(udp_length);
    std::uint16_t udp_checksum = net::internet_checksum(
        frame.data() + udp, udp_length, pseudo_sum);
    if (udp_checksum == 0) udp_checksum = 0xffff;
    (void)write16(frame, udp + 6, udp_checksum);
    return {std::move(frame), EncodeError::None};
}

}  // namespace lob::sim
