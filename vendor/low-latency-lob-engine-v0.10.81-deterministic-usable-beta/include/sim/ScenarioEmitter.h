#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

#include "sim/PacketEncoder.h"
#include "sim/ScenarioDsl.h"

namespace lob::sim {

class PacketTransmitter {
public:
    virtual ~PacketTransmitter() = default;
    [[nodiscard]] virtual bool transmit(ByteView packet) noexcept = 0;
};

enum class EmissionFormat : std::uint8_t {
    MoldUdp64Datagram,
    EthernetFrame,
};

enum class EmissionError : std::uint8_t {
    None,
    InvalidInterval,
    PacketEncodingFailed,
    MutationFailed,
    IncompatibleMutation,
    TransmitFailed,
};

struct EmissionConfig final {
    EmissionFormat format = EmissionFormat::MoldUdp64Datagram;
    EthernetIpv4UdpConfig network{};
    std::uint64_t packet_interval_ns = 0;
};

struct EmissionResult final {
    EmissionError error = EmissionError::None;
    std::size_t packets_sent = 0;
    std::size_t packet_index = 0;

    [[nodiscard]] explicit operator bool() const noexcept {
        return error == EmissionError::None;
    }
};

enum class TransmitterOpenError : std::uint8_t {
    None,
    InvalidConfig,
    UnsupportedPlatform,
    InterfaceNotFound,
    PrivilegeRequired,
    OpenFailed,
    ConfigureFailed,
};

struct TransmitterOpenResult final {
    std::unique_ptr<PacketTransmitter> transmitter;
    TransmitterOpenError error = TransmitterOpenError::None;
    int system_error = 0;

    [[nodiscard]] explicit operator bool() const noexcept {
        return transmitter != nullptr && error == TransmitterOpenError::None;
    }
};

struct UdpTransmitterConfig final {
    std::string destination_address;
    std::uint16_t destination_port = 0;
    std::string source_address;
    std::uint16_t source_port = 0;
    std::uint8_t multicast_ttl = 1;
    bool multicast_loopback = false;
};

[[nodiscard]] EmissionResult emit_scenario(
    const Scenario& scenario,
    const EmissionConfig& config,
    PacketTransmitter& transmitter);

// Opens a UDP payload transmitter. An optional source address also selects the
// multicast egress interface. No protocol fallback is performed on failure.
[[nodiscard]] TransmitterOpenResult open_udp_transmitter(
    const UdpTransmitterConfig& config);

// Opens a privileged full-frame transmitter for one named interface. Linux
// uses AF_PACKET and macOS uses BPF. Unsupported systems fail explicitly.
[[nodiscard]] TransmitterOpenResult open_raw_ethernet_transmitter(
    const std::string& interface_name);

}  // namespace lob::sim
