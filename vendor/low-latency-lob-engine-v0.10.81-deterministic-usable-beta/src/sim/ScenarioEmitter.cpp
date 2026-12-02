#include "sim/ScenarioEmitter.h"

#include <cerrno>
#include <chrono>
#include <cstring>
#include <limits>
#include <thread>
#include <utility>
#include <vector>

#include "sim/ScenarioMutation.h"

#if defined(__linux__)
#include <arpa/inet.h>
#include <net/ethernet.h>
#include <net/if.h>
#include <netpacket/packet.h>
#include <sys/socket.h>
#include <unistd.h>
#elif defined(__APPLE__)
#include <arpa/inet.h>
#include <fcntl.h>
#include <net/bpf.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace lob::sim {
namespace {

#if defined(__linux__) || defined(__APPLE__)
class UdpTransmitter final : public PacketTransmitter {
public:
    UdpTransmitter(int descriptor, const sockaddr_in& destination) noexcept
        : descriptor_(descriptor), destination_(destination) {}

    ~UdpTransmitter() override { ::close(descriptor_); }

    bool transmit(ByteView packet) noexcept override {
        const auto sent = ::sendto(
            descriptor_, packet.data(), packet.size(), MSG_DONTWAIT,
            reinterpret_cast<const sockaddr*>(&destination_),
            sizeof(destination_));
        return sent >= 0 && static_cast<std::size_t>(sent) == packet.size();
    }

private:
    int descriptor_;
    sockaddr_in destination_{};
};
#endif

#if defined(__linux__)
class RawEthernetTransmitter final : public PacketTransmitter {
public:
    RawEthernetTransmitter(int descriptor, unsigned interface_index) noexcept
        : descriptor_(descriptor), interface_index_(interface_index) {}

    ~RawEthernetTransmitter() override { ::close(descriptor_); }

    bool transmit(ByteView packet) noexcept override {
        if (packet.size() < ETH_HLEN) return false;
        sockaddr_ll destination{};
        destination.sll_family = AF_PACKET;
        destination.sll_protocol = htons(ETH_P_ALL);
        destination.sll_ifindex = static_cast<int>(interface_index_);
        destination.sll_halen = ETH_ALEN;
        std::memcpy(destination.sll_addr, packet.data(), ETH_ALEN);
        const auto sent = ::sendto(
            descriptor_, packet.data(), packet.size(), MSG_DONTWAIT,
            reinterpret_cast<const sockaddr*>(&destination),
            sizeof(destination));
        return sent >= 0 && static_cast<std::size_t>(sent) == packet.size();
    }

private:
    int descriptor_;
    unsigned interface_index_;
};
#elif defined(__APPLE__)
class RawEthernetTransmitter final : public PacketTransmitter {
public:
    explicit RawEthernetTransmitter(int descriptor) noexcept
        : descriptor_(descriptor) {}

    ~RawEthernetTransmitter() override { ::close(descriptor_); }

    bool transmit(ByteView packet) noexcept override {
        const auto sent = ::write(descriptor_, packet.data(), packet.size());
        return sent >= 0 && static_cast<std::size_t>(sent) == packet.size();
    }

private:
    int descriptor_;
};
#endif

bool is_multicast(const in_addr& address) noexcept {
    return IN_MULTICAST(ntohl(address.s_addr));
}

}  // namespace

EmissionResult emit_scenario(const Scenario& scenario,
                             const EmissionConfig& config,
    PacketTransmitter& transmitter) {
    const auto start = std::chrono::steady_clock::now();
    std::uint64_t total_delay = 0;
    for (std::size_t index = 1; index < scenario.packets.size(); ++index) {
        const auto interval = scenario.packets[index].delay_before_ns.value_or(
            config.packet_interval_ns);
        if (interval > std::numeric_limits<std::uint64_t>::max() - total_delay) {
            return {EmissionError::InvalidInterval, 0, 0};
        }
        total_delay += interval;
    }
    if (total_delay > static_cast<std::uint64_t>(
                          std::numeric_limits<std::int64_t>::max())) {
        return {EmissionError::InvalidInterval, 0, 0};
    }
    if (total_delay != 0) {
        const auto delay = std::chrono::duration_cast<
            std::chrono::steady_clock::duration>(std::chrono::nanoseconds{
                static_cast<std::int64_t>(total_delay)});
        if (delay > std::chrono::steady_clock::time_point::max() - start) {
            return {EmissionError::InvalidInterval, 0, 0};
        }
    }
    std::uint64_t elapsed = 0;
    for (std::size_t packet_index = 0;
         packet_index < scenario.packets.size(); ++packet_index) {
        const auto& packet = scenario.packets[packet_index];
        if (packet_index != 0) {
            elapsed += packet.delay_before_ns.value_or(
                config.packet_interval_ns);
            if (elapsed != 0) {
                std::this_thread::sleep_until(
                    start + std::chrono::nanoseconds{
                        static_cast<std::int64_t>(elapsed)});
            }
        }
        const std::string_view packet_session = packet.session.empty()
            ? std::string_view{scenario.session}
            : std::string_view{packet.session};
        EncodeResult encoded;
        if (packet.kind == ScenarioPacketKind::Data) {
            std::vector<ByteView> messages;
            messages.reserve(packet.messages.size());
            for (const auto& message : packet.messages) {
                messages.emplace_back(message);
            }
            encoded = encode_mold_data(
                packet_session, packet.first_sequence, messages);
        } else {
            encoded = encode_mold_control(
                packet_session, packet.first_sequence,
                packet.kind == ScenarioPacketKind::EndOfSession);
        }
        if (!encoded) {
            return {EmissionError::PacketEncodingFailed,
                    packet_index, packet_index};
        }
        if (!apply_mutations(
                encoded.bytes, packet.mutations, MutationLayer::MoldUdp64)) {
            return {EmissionError::MutationFailed,
                    packet_index, packet_index};
        }
        if (config.format == EmissionFormat::EthernetFrame) {
            auto network = config.network;
            network.identification = static_cast<std::uint16_t>(
                network.identification + packet_index);
            encoded = encode_ethernet_ipv4_udp(network, encoded.bytes);
            if (!encoded) {
                return {EmissionError::PacketEncodingFailed,
                        packet_index, packet_index};
            }
            if (!apply_mutations(
                    encoded.bytes, packet.mutations, MutationLayer::Ethernet)) {
                return {EmissionError::MutationFailed,
                        packet_index, packet_index};
            }
        } else if (has_mutations(
                       packet.mutations, MutationLayer::Ethernet)) {
            return {EmissionError::IncompatibleMutation,
                    packet_index, packet_index};
        }
        if (!transmitter.transmit(encoded.bytes)) {
            return {EmissionError::TransmitFailed, packet_index, packet_index};
        }
    }
    return {EmissionError::None, scenario.packets.size(), 0};
}

TransmitterOpenResult open_udp_transmitter(
    const UdpTransmitterConfig& config) {
#if !defined(__linux__) && !defined(__APPLE__)
    (void)config;
    return {nullptr, TransmitterOpenError::UnsupportedPlatform, 0};
#else
    sockaddr_in destination{};
#if defined(__APPLE__)
    destination.sin_len = sizeof(destination);
#endif
    destination.sin_family = AF_INET;
    destination.sin_port = htons(config.destination_port);
    if (config.destination_port == 0 || config.multicast_ttl == 0 ||
        ::inet_pton(AF_INET, config.destination_address.c_str(),
                    &destination.sin_addr) != 1) {
        return {nullptr, TransmitterOpenError::InvalidConfig, 0};
    }
    in_addr source{};
    if (!config.source_address.empty() &&
        ::inet_pton(AF_INET, config.source_address.c_str(), &source) != 1) {
        return {nullptr, TransmitterOpenError::InvalidConfig, 0};
    }
    const int descriptor = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (descriptor < 0) {
        return {nullptr, TransmitterOpenError::OpenFailed, errno};
    }
    const auto configure_failed = [&](int error) {
        ::close(descriptor);
        return TransmitterOpenResult{
            nullptr, TransmitterOpenError::ConfigureFailed, error};
    };
    if (!config.source_address.empty() || config.source_port != 0) {
        sockaddr_in local{};
#if defined(__APPLE__)
        local.sin_len = sizeof(local);
#endif
        local.sin_family = AF_INET;
        local.sin_port = htons(config.source_port);
        local.sin_addr.s_addr = config.source_address.empty()
            ? htonl(INADDR_ANY) : source.s_addr;
        if (::bind(descriptor, reinterpret_cast<const sockaddr*>(&local),
                   sizeof(local)) != 0) {
            return configure_failed(errno);
        }
    }
    if (is_multicast(destination.sin_addr)) {
        const unsigned char ttl = config.multicast_ttl;
        const unsigned char loopback = config.multicast_loopback ? 1 : 0;
        if (::setsockopt(descriptor, IPPROTO_IP, IP_MULTICAST_TTL,
                         &ttl, sizeof(ttl)) != 0 ||
            ::setsockopt(descriptor, IPPROTO_IP, IP_MULTICAST_LOOP,
                         &loopback, sizeof(loopback)) != 0 ||
            (!config.source_address.empty() &&
             ::setsockopt(descriptor, IPPROTO_IP, IP_MULTICAST_IF,
                          &source, sizeof(source)) != 0)) {
            return configure_failed(errno);
        }
    }
    return {std::make_unique<UdpTransmitter>(descriptor, destination),
            TransmitterOpenError::None, 0};
#endif
}

TransmitterOpenResult open_raw_ethernet_transmitter(
    const std::string& interface_name) {
#if !defined(__linux__) && !defined(__APPLE__)
    (void)interface_name;
    return {nullptr, TransmitterOpenError::UnsupportedPlatform, 0};
#else
    if (interface_name.empty() || interface_name.size() >= IFNAMSIZ) {
        return {nullptr, TransmitterOpenError::InvalidConfig, 0};
    }
    const unsigned interface_index = ::if_nametoindex(interface_name.c_str());
    if (interface_index == 0) {
        return {nullptr, TransmitterOpenError::InterfaceNotFound, errno};
    }
    if (::geteuid() != 0) {
        return {nullptr, TransmitterOpenError::PrivilegeRequired, EACCES};
    }
#if defined(__linux__)
    const int descriptor = ::socket(AF_PACKET, SOCK_RAW, htons(ETH_P_ALL));
    if (descriptor < 0) {
        return {nullptr,
                errno == EACCES || errno == EPERM
                    ? TransmitterOpenError::PrivilegeRequired
                    : TransmitterOpenError::OpenFailed,
                errno};
    }
    return {std::make_unique<RawEthernetTransmitter>(
                descriptor, interface_index),
            TransmitterOpenError::None, 0};
#else
    int descriptor = -1;
    for (int index = 0; index < 256; ++index) {
        const std::string device = "/dev/bpf" + std::to_string(index);
        descriptor = ::open(device.c_str(), O_RDWR);
        if (descriptor >= 0) break;
        if (errno != EBUSY) {
            return {nullptr,
                    errno == EACCES || errno == EPERM
                        ? TransmitterOpenError::PrivilegeRequired
                        : TransmitterOpenError::OpenFailed,
                    errno};
        }
    }
    if (descriptor < 0) {
        return {nullptr, TransmitterOpenError::OpenFailed, EBUSY};
    }
    ifreq request{};
    std::memcpy(request.ifr_name, interface_name.c_str(),
                interface_name.size() + 1);
    unsigned int header_complete = 1;
    if (::ioctl(descriptor, BIOCSETIF, &request) < 0 ||
        ::ioctl(descriptor, BIOCSHDRCMPLT, &header_complete) < 0) {
        const int error = errno;
        ::close(descriptor);
        return {nullptr, TransmitterOpenError::ConfigureFailed, error};
    }
    return {std::make_unique<RawEthernetTransmitter>(descriptor),
            TransmitterOpenError::None, 0};
#endif
#endif
}

}  // namespace lob::sim
