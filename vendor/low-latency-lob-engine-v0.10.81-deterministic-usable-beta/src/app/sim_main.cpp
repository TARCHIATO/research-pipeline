#include <charconv>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <string>

#include "sim/ScenarioDsl.h"
#include "sim/ScenarioEmitter.h"
#include "sim/ScenarioPcap.h"

namespace {

int usage() {
    std::cerr
        << "Usage: lob-sim pcap <scenario.dsl> <output.pcap>\n"
        << "       lob-sim udp <scenario.dsl> <destination-ip> <port>\n"
        << "       lob-sim raw <scenario.dsl> <interface>\n";
    return 64;
}

bool load_scenario(const char* path, lob::sim::Scenario& output) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        std::cerr << "lob-sim: cannot open scenario: " << path << '\n';
        return false;
    }
    const std::string source{
        std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
    if (!input.eof() && input.fail()) {
        std::cerr << "lob-sim: cannot read scenario\n";
        return false;
    }
    const auto scenario = lob::sim::parse_scenario(source);
    if (!scenario) {
        std::cerr << "lob-sim: scenario line " << scenario.line << ": "
                  << scenario.detail << '\n';
        return false;
    }
    output = scenario.scenario;
    return true;
}

bool parse_port(std::string_view text, std::uint16_t& output) {
    unsigned value = 0;
    const auto result = std::from_chars(
        text.data(), text.data() + text.size(), value);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size() ||
        value == 0 || value > std::numeric_limits<std::uint16_t>::max()) {
        return false;
    }
    output = static_cast<std::uint16_t>(value);
    return true;
}

const char* open_error_name(lob::sim::TransmitterOpenError error) {
    using Error = lob::sim::TransmitterOpenError;
    switch (error) {
        case Error::InvalidConfig: return "invalid configuration";
        case Error::UnsupportedPlatform: return "unsupported platform";
        case Error::InterfaceNotFound: return "interface not found";
        case Error::PrivilegeRequired: return "root privileges required";
        case Error::OpenFailed: return "open failed";
        case Error::ConfigureFailed: return "configuration failed";
        case Error::None: return "none";
    }
    return "unknown";
}

int emit(lob::sim::Scenario& scenario,
         lob::sim::TransmitterOpenResult opened,
         lob::sim::EmissionConfig config,
         std::string_view mode) {
    if (!opened) {
        std::cerr << "lob-sim: " << mode << " transmitter: "
                  << open_error_name(opened.error);
        if (opened.system_error != 0) {
            std::cerr << " (system error " << opened.system_error << ')';
        }
        std::cerr << '\n';
        return opened.error == lob::sim::TransmitterOpenError::PrivilegeRequired
            ? 77 : 1;
    }
    const auto result = lob::sim::emit_scenario(
        scenario, config, *opened.transmitter);
    if (!result) {
        std::cerr << "lob-sim: " << mode << " emission failed at packet "
                  << result.packet_index << " after " << result.packets_sent
                  << " successful packets\n";
        return 1;
    }
    std::cout << "lob-sim: sent " << result.packets_sent << ' ' << mode
              << " packets\n";
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) return usage();
    const std::string_view mode{argv[1]};
    if ((mode == "pcap" || mode == "raw") && argc != 4) return usage();
    if (mode == "udp" && argc != 5) return usage();
    if (mode != "pcap" && mode != "udp" && mode != "raw") return usage();

    lob::sim::Scenario scenario;
    if (!load_scenario(argv[2], scenario)) return 1;
    if (mode == "udp") {
        std::uint16_t port = 0;
        if (!parse_port(argv[4], port)) {
            std::cerr << "lob-sim: invalid UDP destination port\n";
            return 64;
        }
        lob::sim::UdpTransmitterConfig endpoint;
        endpoint.destination_address = argv[3];
        endpoint.destination_port = port;
        lob::sim::EmissionConfig config;
        config.packet_interval_ns = 1'000'000;
        return emit(scenario, lob::sim::open_udp_transmitter(endpoint),
                    config, "UDP");
    }
    if (mode == "raw") {
        lob::sim::EmissionConfig config;
        config.format = lob::sim::EmissionFormat::EthernetFrame;
        config.network = lob::sim::default_pcap_config().network;
        config.packet_interval_ns = 1'000'000;
        return emit(scenario, lob::sim::open_raw_ethernet_transmitter(argv[3]),
                    config, "raw Ethernet");
    }

    const auto capture = lob::sim::encode_scenario_pcap(
        scenario, lob::sim::default_pcap_config());
    if (!capture) {
        std::cerr << "lob-sim: packet encoding failed at packet "
                  << capture.packet_index << '\n';
        return 1;
    }
    if (lob::sim::write_pcap_file(argv[3], capture.bytes) !=
        lob::sim::PcapEncodeError::None) {
        std::cerr << "lob-sim: cannot write capture: " << argv[3] << '\n';
        return 1;
    }
    std::cout << "lob-sim: wrote " << scenario.packets.size()
              << " packets and " << capture.bytes.size() << " bytes\n";
    return 0;
}
