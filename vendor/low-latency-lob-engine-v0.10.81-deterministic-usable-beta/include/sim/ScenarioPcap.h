#pragma once

#include <cstdint>
#include <string>

#include "sim/PacketEncoder.h"
#include "sim/ScenarioDsl.h"

namespace lob::sim {

enum class PcapEncodeError : std::uint8_t {
    None,
    InvalidTimestamp,
    PacketEncodingFailed,
    MutationFailed,
    CaptureTooLarge,
    IoError,
};

struct PcapConfig final {
    EthernetIpv4UdpConfig network{};
    std::uint64_t first_timestamp_ns = 1'700'000'000'000'000'000ULL;
    std::uint64_t packet_interval_ns = 1'000'000;
    std::uint32_t snap_length = 65'535;
};

struct PcapEncodeResult final {
    Bytes bytes;
    PcapEncodeError error = PcapEncodeError::None;
    std::size_t packet_index = 0;

    [[nodiscard]] explicit operator bool() const noexcept {
        return error == PcapEncodeError::None;
    }
};

[[nodiscard]] PcapConfig default_pcap_config() noexcept;

// Produces a complete little-endian, nanosecond-resolution classic PCAP file.
// The result is deterministic for equal scenario and configuration values.
[[nodiscard]] PcapEncodeResult encode_scenario_pcap(
    const Scenario& scenario,
    const PcapConfig& config);

// Writes a fully compiled capture. No file is opened when encoding failed.
[[nodiscard]] PcapEncodeError write_pcap_file(
    const std::string& path,
    ByteView capture) noexcept;

}  // namespace lob::sim
