#include "sim/ScenarioPcap.h"

#include <atomic>
#include <filesystem>
#include <fstream>
#include <limits>
#include <span>
#include <vector>

#include <unistd.h>

#include "sim/ScenarioMutation.h"

namespace lob::sim {
namespace {

constexpr std::size_t global_header_size = 24;
constexpr std::size_t record_header_size = 16;
constexpr std::uint32_t ethernet_link_type = 1;

void append_u16_le(Bytes& output, std::uint16_t value) {
    output.push_back(static_cast<std::uint8_t>(value));
    output.push_back(static_cast<std::uint8_t>(value >> 8U));
}

void append_u32_le(Bytes& output, std::uint32_t value) {
    for (std::uint8_t index = 0; index < 4; ++index) {
        output.push_back(static_cast<std::uint8_t>(value >> (index * 8U)));
    }
}

bool can_append(std::size_t current, std::size_t addition) noexcept {
    return addition <= std::numeric_limits<std::size_t>::max() - current;
}

}  // namespace

PcapConfig default_pcap_config() noexcept {
    PcapConfig config;
    config.network.source_mac = {0x02, 0, 0, 0, 0, 1};
    config.network.destination_mac = {0x01, 0, 0x5e, 1, 1, 1};
    config.network.source_address = {10, 0, 0, 1};
    config.network.destination_address = {239, 1, 1, 1};
    config.network.source_port = 30'000;
    config.network.destination_port = 30'001;
    config.network.ttl = 32;
    return config;
}

PcapEncodeResult encode_scenario_pcap(const Scenario& scenario,
                                      const PcapConfig& config) {
    if (config.snap_length == 0 ||
        config.first_timestamp_ns / 1'000'000'000ULL >
            std::numeric_limits<std::uint32_t>::max()) {
        return {{}, PcapEncodeError::InvalidTimestamp, 0};
    }

    Bytes output;
    output.reserve(global_header_size + scenario.packets.size() * 128U);
    output.insert(output.end(), {0x4d, 0x3c, 0xb2, 0xa1});
    append_u16_le(output, 2);
    append_u16_le(output, 4);
    append_u32_le(output, 0);
    append_u32_le(output, 0);
    append_u32_le(output, config.snap_length);
    append_u32_le(output, ethernet_link_type);

    std::uint64_t timestamp = config.first_timestamp_ns;
    for (std::size_t packet_index = 0;
         packet_index < scenario.packets.size(); ++packet_index) {
        const auto& packet = scenario.packets[packet_index];
        if (packet_index != 0) {
            const auto interval = packet.delay_before_ns.value_or(
                config.packet_interval_ns);
            if (interval > std::numeric_limits<std::uint64_t>::max() - timestamp) {
                return {{}, PcapEncodeError::InvalidTimestamp, packet_index};
            }
            timestamp += interval;
        }
        const std::string_view packet_session = packet.session.empty()
            ? std::string_view{scenario.session}
            : std::string_view{packet.session};
        EncodeResult mold;
        if (packet.kind == ScenarioPacketKind::Data) {
            std::vector<ByteView> messages;
            messages.reserve(packet.messages.size());
            for (const auto& message : packet.messages) {
                messages.emplace_back(message);
            }
            mold = encode_mold_data(
                packet_session, packet.first_sequence, messages);
        } else {
            mold = encode_mold_control(
                packet_session, packet.first_sequence,
                packet.kind == ScenarioPacketKind::EndOfSession);
        }
        if (!mold) {
            return {{}, PcapEncodeError::PacketEncodingFailed, packet_index};
        }
        if (!apply_mutations(
                mold.bytes, packet.mutations, MutationLayer::MoldUdp64)) {
            return {{}, PcapEncodeError::MutationFailed, packet_index};
        }
        auto network = config.network;
        network.identification = static_cast<std::uint16_t>(
            network.identification + packet_index);
        auto frame = encode_ethernet_ipv4_udp(network, mold.bytes);
        if (!frame) {
            return {{}, PcapEncodeError::PacketEncodingFailed, packet_index};
        }
        if (!apply_mutations(
                frame.bytes, packet.mutations, MutationLayer::Ethernet)) {
            return {{}, PcapEncodeError::MutationFailed, packet_index};
        }
        if (frame.bytes.size() > config.snap_length ||
            frame.bytes.size() > std::numeric_limits<std::uint32_t>::max() ||
            !can_append(output.size(), record_header_size + frame.bytes.size())) {
            return {{}, PcapEncodeError::CaptureTooLarge, packet_index};
        }
        const auto seconds = timestamp / 1'000'000'000ULL;
        if (seconds > std::numeric_limits<std::uint32_t>::max()) {
            return {{}, PcapEncodeError::InvalidTimestamp, packet_index};
        }
        const auto fraction = static_cast<std::uint32_t>(
            timestamp % 1'000'000'000ULL);
        const auto length = static_cast<std::uint32_t>(frame.bytes.size());
        append_u32_le(output, static_cast<std::uint32_t>(seconds));
        append_u32_le(output, fraction);
        append_u32_le(output, length);
        append_u32_le(output, length);
        output.insert(output.end(), frame.bytes.begin(), frame.bytes.end());
    }
    return {std::move(output), PcapEncodeError::None, 0};
}

PcapEncodeError write_pcap_file(const std::string& path,
                                ByteView capture) noexcept {
    std::filesystem::path temporary;
    try {
        if (path.empty() || capture.empty() ||
            capture.size() > static_cast<std::size_t>(
                std::numeric_limits<std::streamsize>::max())) {
            return PcapEncodeError::IoError;
        }
        static std::atomic_uint64_t counter{0};
        const std::filesystem::path target{path};
        temporary = target;
        temporary += ".tmp." + std::to_string(::getpid()) + "." +
            std::to_string(counter.fetch_add(1, std::memory_order_relaxed));
        {
            std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
            if (!output) return PcapEncodeError::IoError;
            output.write(reinterpret_cast<const char*>(capture.data()),
                         static_cast<std::streamsize>(capture.size()));
            output.flush();
            if (!output) {
                output.close();
                std::filesystem::remove(temporary);
                return PcapEncodeError::IoError;
            }
        }
        if (std::filesystem::file_size(temporary) != capture.size()) {
            std::filesystem::remove(temporary);
            return PcapEncodeError::IoError;
        }
        std::filesystem::rename(temporary, target);
        return PcapEncodeError::None;
    } catch (...) {
        if (!temporary.empty()) {
            std::error_code ignored;
            std::filesystem::remove(temporary, ignored);
        }
        return PcapEncodeError::IoError;
    }
}

}  // namespace lob::sim
