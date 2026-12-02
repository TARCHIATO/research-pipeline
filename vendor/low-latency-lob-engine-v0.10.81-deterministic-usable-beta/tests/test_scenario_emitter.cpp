#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

#include "net/EthernetIpUdp.h"
#include "net/MoldUdp64.h"
#include "sim/ScenarioEmitter.h"
#include "sim/ScenarioPcap.h"

#if defined(__linux__) || defined(__APPLE__)
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

namespace {

class RecordingTransmitter final : public lob::sim::PacketTransmitter {
public:
    bool transmit(lob::sim::ByteView packet) noexcept override {
        packets.emplace_back(packet.begin(), packet.end());
        return fail_after == 0 || packets.size() <= fail_after;
    }

    std::size_t fail_after = 0;
    std::vector<lob::sim::Bytes> packets;
};

lob::sim::Scenario scenario() {
    const auto parsed = lob::sim::parse_scenario(
        "session TESTSESS01\n"
        "packet sequence=42\n"
        "S locate=0 tracking=2 timestamp=3 event=O\n"
        "packet sequence=43\n"
        "D locate=1 tracking=3 timestamp=4 order=9000000000\n"
        "end\n");
    assert(parsed);
    return parsed.scenario;
}

void test_recorded_udp_payloads() {
    RecordingTransmitter output;
    const auto result = lob::sim::emit_scenario(
        scenario(), lob::sim::EmissionConfig{}, output);
    assert(result);
    assert(result.packets_sent == 2);
    assert(output.packets.size() == 2);

    net::MoldPacketView first;
    net::MoldPacketView second;
    assert(net::parse_mold_packet(
        output.packets[0].data(),
        static_cast<std::uint32_t>(output.packets[0].size()), first) ==
        net::MoldParseError::None);
    assert(net::parse_mold_packet(
        output.packets[1].data(),
        static_cast<std::uint32_t>(output.packets[1].size()), second) ==
        net::MoldParseError::None);
    assert(first.first_sequence == 42 && first.message_count == 1);
    assert(second.first_sequence == 43 && second.message_count == 1);
}

void test_recorded_ethernet_frames() {
    RecordingTransmitter output;
    lob::sim::EmissionConfig config;
    config.format = lob::sim::EmissionFormat::EthernetFrame;
    config.network = lob::sim::default_pcap_config().network;
    const auto result = lob::sim::emit_scenario(scenario(), config, output);
    assert(result);
    assert(output.packets.size() == 2);

    for (std::size_t index = 0; index < output.packets.size(); ++index) {
        net::UdpPayloadView udp;
        const auto frame = net::extract_udp_payload(
            output.packets[index].data(),
            static_cast<std::uint32_t>(output.packets[index].size()),
            udp, true);
        assert(frame.is_udp());
        assert(udp.destination_port == config.network.destination_port);
        net::MoldPacketView mold;
        assert(net::parse_mold_packet(udp.data, udp.length, mold) ==
               net::MoldParseError::None);
        assert(mold.first_sequence == 42 + index);
    }
}

void test_control_packets() {
    const auto parsed = lob::sim::parse_scenario(
        "session TESTSESS01\nheartbeat sequence=50\n"
        "end_session sequence=50\nend\n");
    assert(parsed);
    RecordingTransmitter output;
    const auto result = lob::sim::emit_scenario(
        parsed.scenario, lob::sim::EmissionConfig{}, output);
    assert(result && output.packets.size() == 2);
    for (std::size_t index = 0; index < output.packets.size(); ++index) {
        net::MoldPacketView mold;
        assert(net::parse_mold_packet(
            output.packets[index].data(),
            static_cast<std::uint32_t>(output.packets[index].size()), mold) ==
            net::MoldParseError::None);
        assert(mold.first_sequence == 50);
        assert(mold.kind == (index == 0
            ? net::MoldPacketKind::Heartbeat
            : net::MoldPacketKind::EndOfSession));
    }
}

void test_repeated_burst_packets() {
    const auto parsed = lob::sim::parse_scenario(
        "session TESTSESS01\npacket sequence=42\n"
        "S locate=0 tracking=1 timestamp=1 event=O\n"
        "repeat count=2 interval_ns=0\nend\n");
    assert(parsed);
    RecordingTransmitter output;
    const auto result = lob::sim::emit_scenario(
        parsed.scenario, lob::sim::EmissionConfig{}, output);
    assert(result && output.packets.size() == 3);
    for (std::size_t index = 0; index < output.packets.size(); ++index) {
        net::MoldPacketView mold;
        assert(net::parse_mold_packet(
            output.packets[index].data(),
            static_cast<std::uint32_t>(output.packets[index].size()), mold) ==
            net::MoldParseError::None);
        assert(mold.first_sequence == 42 + index);
    }
}

void test_failure_accounting_and_interval_validation() {
    RecordingTransmitter failing;
    failing.fail_after = 1;
    const auto failed = lob::sim::emit_scenario(
        scenario(), lob::sim::EmissionConfig{}, failing);
    assert(!failed);
    assert(failed.error == lob::sim::EmissionError::TransmitFailed);
    assert(failed.packets_sent == 1);
    assert(failed.packet_index == 1);

    RecordingTransmitter interval_output;
    lob::sim::EmissionConfig invalid_interval;
    invalid_interval.packet_interval_ns =
        std::numeric_limits<std::uint64_t>::max();
    const auto interval = lob::sim::emit_scenario(
        scenario(), invalid_interval, interval_output);
    assert(!interval);
    assert(interval.error == lob::sim::EmissionError::InvalidInterval);
    assert(interval.packets_sent == 0);
    assert(interval_output.packets.empty());
}

#if defined(__linux__) || defined(__APPLE__)
void test_udp_socket_transmitter() {
    const int receiver = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    assert(receiver >= 0);
    sockaddr_in local{};
#if defined(__APPLE__)
    local.sin_len = sizeof(local);
#endif
    local.sin_family = AF_INET;
    local.sin_port = 0;
    assert(::inet_pton(AF_INET, "127.0.0.1", &local.sin_addr) == 1);
    assert(::bind(receiver, reinterpret_cast<const sockaddr*>(&local),
                  sizeof(local)) == 0);
    socklen_t local_size = sizeof(local);
    assert(::getsockname(receiver, reinterpret_cast<sockaddr*>(&local),
                         &local_size) == 0);
    timeval timeout{};
    timeout.tv_sec = 1;
    assert(::setsockopt(receiver, SOL_SOCKET, SO_RCVTIMEO,
                        &timeout, sizeof(timeout)) == 0);

    lob::sim::UdpTransmitterConfig endpoint;
    endpoint.destination_address = "127.0.0.1";
    endpoint.destination_port = ntohs(local.sin_port);
    auto opened = lob::sim::open_udp_transmitter(endpoint);
    assert(opened);

    auto input = scenario();
    input.packets.resize(1);
    const auto emitted = lob::sim::emit_scenario(
        input, lob::sim::EmissionConfig{}, *opened.transmitter);
    assert(emitted && emitted.packets_sent == 1);

    std::array<std::uint8_t, 256> bytes{};
    const auto received = ::recv(receiver, bytes.data(), bytes.size(), 0);
    assert(received > 0);
    net::MoldPacketView mold;
    assert(net::parse_mold_packet(
        bytes.data(), static_cast<std::uint32_t>(received), mold) ==
        net::MoldParseError::None);
    assert(mold.first_sequence == 42);
    ::close(receiver);

    endpoint.destination_address = "not-an-ip";
    assert(!lob::sim::open_udp_transmitter(endpoint));
    const auto raw = lob::sim::open_raw_ethernet_transmitter(
        "lob9999");
    assert(!raw);
    assert(raw.error == lob::sim::TransmitterOpenError::InterfaceNotFound);
    if (::geteuid() != 0) {
#if defined(__APPLE__)
        const auto privileged =
            lob::sim::open_raw_ethernet_transmitter("lo0");
#else
        const auto privileged =
            lob::sim::open_raw_ethernet_transmitter("lo");
#endif
        assert(!privileged);
        assert(privileged.error ==
               lob::sim::TransmitterOpenError::PrivilegeRequired);
    }
}
#endif

}  // namespace

int main() {
    test_recorded_udp_payloads();
    test_recorded_ethernet_frames();
    test_control_packets();
    test_repeated_burst_packets();
    test_failure_accounting_and_interval_validation();
#if defined(__linux__) || defined(__APPLE__)
    test_udp_socket_transmitter();
#endif
    return 0;
}
