#include <cassert>
#include <cstdint>
#include <vector>

#include "net/EthernetIpUdp.h"
#include "net/MoldUdp64.h"
#include "sim/ScenarioDsl.h"
#include "sim/ScenarioEmitter.h"
#include "sim/ScenarioPcap.h"

namespace {

class RecordingTransmitter final : public lob::sim::PacketTransmitter {
public:
    bool transmit(lob::sim::ByteView packet) noexcept override {
        packets.emplace_back(packet.begin(), packet.end());
        return true;
    }

    std::vector<lob::sim::Bytes> packets;
};

lob::sim::Scenario parse(std::string_view fault) {
    const std::string source =
        "session TESTSESS01\npacket sequence=10\n"
        "S locate=0 tracking=1 timestamp=2 event=O\n" +
        std::string{fault} + "\nend\n";
    const auto parsed = lob::sim::parse_scenario(source);
    assert(parsed);
    return parsed.scenario;
}

void test_mold_mutations() {
    RecordingTransmitter unknown_type;
    const auto unknown = lob::sim::emit_scenario(
        parse("fault layer=mold offset=22 value=90"),
        lob::sim::EmissionConfig{}, unknown_type);
    assert(unknown && unknown_type.packets.size() == 1);
    net::MoldPacketView mold;
    assert(net::parse_mold_packet(
        unknown_type.packets[0].data(),
        static_cast<std::uint32_t>(unknown_type.packets[0].size()), mold) ==
        net::MoldParseError::None);
    char type = 0;
    net::for_each_mold_message(mold, [&](const net::MoldMessageView& message) {
        type = static_cast<char>(message.data[0]);
    });
    assert(type == 'Z');

    RecordingTransmitter truncated;
    const auto truncation = lob::sim::emit_scenario(
        parse("fault layer=mold truncate=1"),
        lob::sim::EmissionConfig{}, truncated);
    assert(truncation && truncated.packets.size() == 1);
    assert(net::parse_mold_packet(
        truncated.packets[0].data(),
        static_cast<std::uint32_t>(truncated.packets[0].size()), mold) ==
        net::MoldParseError::TruncatedMessage);

    RecordingTransmitter invalid;
    const auto invalid_result = lob::sim::emit_scenario(
        parse("fault layer=mold offset=999 value=0"),
        lob::sim::EmissionConfig{}, invalid);
    assert(!invalid_result);
    assert(invalid_result.error == lob::sim::EmissionError::MutationFailed);
    assert(invalid.packets.empty());
}

void test_ethernet_mutation_and_transport_contract() {
    const auto input = parse("fault layer=ethernet truncate=1");
    RecordingTransmitter udp;
    const auto incompatible = lob::sim::emit_scenario(
        input, lob::sim::EmissionConfig{}, udp);
    assert(!incompatible);
    assert(incompatible.error ==
           lob::sim::EmissionError::IncompatibleMutation);
    assert(udp.packets.empty());

    RecordingTransmitter raw;
    lob::sim::EmissionConfig frame_config;
    frame_config.format = lob::sim::EmissionFormat::EthernetFrame;
    frame_config.network = lob::sim::default_pcap_config().network;
    const auto emitted = lob::sim::emit_scenario(input, frame_config, raw);
    assert(emitted && raw.packets.size() == 1);
    net::UdpPayloadView payload;
    const auto parsed = net::extract_udp_payload(
        raw.packets[0].data(),
        static_cast<std::uint32_t>(raw.packets[0].size()), payload, true);
    assert(!parsed.is_udp());

    const auto capture = lob::sim::encode_scenario_pcap(
        input, lob::sim::default_pcap_config());
    assert(capture);
    constexpr std::size_t pcap_headers = 24 + 16;
    assert(capture.bytes.size() > pcap_headers);
    const auto capture_frame_size = capture.bytes.size() - pcap_headers;
    assert(capture_frame_size == raw.packets[0].size());
    assert(!net::extract_udp_payload(
        capture.bytes.data() + pcap_headers,
        static_cast<std::uint32_t>(capture_frame_size), payload, true).is_udp());
}

void test_fault_dsl_and_sequence_campaigns() {
    auto invalid = lob::sim::parse_scenario(
        "session TESTSESS01\nheartbeat sequence=1\n"
        "fault layer=mold truncate=0\nend\n");
    assert(!invalid && invalid.error == lob::sim::DslError::InvalidValue);
    invalid = lob::sim::parse_scenario(
        "session TESTSESS01\nheartbeat sequence=1\n"
        "fault layer=mold offset=0 value=256\nend\n");
    assert(!invalid && invalid.error == lob::sim::DslError::InvalidValue);

    const auto sequence = lob::sim::parse_scenario(
        "session TESTSESS01\nheartbeat sequence=10\n"
        "heartbeat sequence=12\nheartbeat sequence=10\nend\n");
    assert(sequence && sequence.scenario.packets.size() == 3);
    assert(sequence.scenario.packets[0].first_sequence == 10);
    assert(sequence.scenario.packets[1].first_sequence == 12);
    assert(sequence.scenario.packets[2].first_sequence == 10);
}

}  // namespace

int main() {
    test_mold_mutations();
    test_ethernet_mutation_and_transport_contract();
    test_fault_dsl_and_sequence_campaigns();
    return 0;
}
