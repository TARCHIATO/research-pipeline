#include <cassert>
#include <chrono>
#include <filesystem>
#include <iostream>

#include "io/PcapReader.h"
#include "net/EthernetIpUdp.h"
#include "net/MoldUdp64.h"
#include "sim/ScenarioDsl.h"
#include "sim/ScenarioPcap.h"

int main() {
    const auto scenario = lob::sim::parse_scenario(R"(
session TESTSESS01
packet sequence=10
S locate=0 tracking=1 timestamp=100 event=O
repeat count=2 interval_ns=0
packet sequence=13
D locate=7 tracking=2 timestamp=200 order=9000000000
heartbeat sequence=14
end_session sequence=14
end
)");
    assert(scenario);
    auto config = lob::sim::default_pcap_config();
    config.first_timestamp_ns = 1'700'000'000'123'456'789ULL;
    config.packet_interval_ns = 250;
    const auto first = lob::sim::encode_scenario_pcap(scenario.scenario, config);
    const auto second = lob::sim::encode_scenario_pcap(scenario.scenario, config);
    assert(first && first.bytes == second.bytes);

    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto path = std::filesystem::temp_directory_path() /
        ("lob_scenario_" + std::to_string(nonce) + ".pcap");
    assert(lob::sim::write_pcap_file(path.string(), first.bytes) ==
           lob::sim::PcapEncodeError::None);
    PcapReader reader(path.string());
    const std::uint8_t* frame = nullptr;
    std::uint32_t frame_length = 0;
    std::uint64_t timestamp = 0;
    std::size_t packets = 0;
    while (reader.get_next_packet(frame, frame_length, timestamp)) {
        const std::uint64_t expected_offset[] = {0, 0, 0, 250, 500, 750};
        assert(timestamp == config.first_timestamp_ns + expected_offset[packets]);
        net::UdpPayloadView udp;
        assert(net::extract_udp_payload(frame, frame_length, udp, true).is_udp());
        net::MoldPacketView mold;
        assert(net::parse_mold_packet(udp.data, udp.length, mold) ==
               net::MoldParseError::None);
        assert(mold.session == "TESTSESS01");
        const std::uint64_t expected_sequence[] = {10, 11, 12, 13, 14, 14};
        assert(mold.first_sequence == expected_sequence[packets]);
        if (packets < 4) {
            assert(mold.kind == net::MoldPacketKind::Data);
            assert(mold.message_count == 1);
        } else if (packets == 4) {
            assert(mold.kind == net::MoldPacketKind::Heartbeat);
        } else {
            assert(mold.kind == net::MoldPacketKind::EndOfSession);
        }
        ++packets;
    }
    assert(packets == 6);
    std::filesystem::remove(path);

    config.packet_interval_ns = 0;
    assert(lob::sim::encode_scenario_pcap(scenario.scenario, config));
    config.snap_length = 0;
    assert(!lob::sim::encode_scenario_pcap(scenario.scenario, config));
    std::cout << "Deterministic scenario PCAP tests passed\n";
}
