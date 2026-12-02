#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <vector>

#include "core/IngestionPipeline.h"
#include "net/MoldUdp64.h"
#include "wire/BigEndianWriter.h"

namespace {

template <std::size_t Size>
void put(std::array<std::uint8_t, Size>& bytes, std::size_t offset,
         std::uint64_t value, std::size_t width) {
    assert(lob::wire::write_unsigned(bytes, offset, width, value));
}

template <std::size_t Size>
std::array<std::uint8_t, Size> itch(char type, std::uint16_t locate) {
    std::array<std::uint8_t, Size> message{};
    message[0] = static_cast<std::uint8_t>(type);
    put(message, 1, locate, 2);
    put(message, 3, 1, 2);
    put(message, 5, 100, 6);
    return message;
}

std::array<std::uint8_t, 39> directory_message() {
    auto message = itch<39>('R', 7);
    std::memcpy(message.data() + 11, "TEST    ", 8);
    message[19] = 'Q'; message[20] = 'N'; put(message, 21, 100, 4);
    message[25] = 'N'; message[26] = 'C'; message[27] = ' ';
    message[28] = ' '; message[29] = 'P'; message[30] = 'N';
    message[31] = 'N'; message[32] = '1'; message[33] = 'Y';
    put(message, 34, 1, 4); message[38] = 'N';
    return message;
}

std::array<std::uint8_t, 36> huge_add_message() {
    auto message = itch<36>('A', 7);
    put(message, 11, 9'000'000'000ULL, 8);
    message[19] = 'B'; put(message, 20, 100, 4);
    std::memcpy(message.data() + 24, "TEST    ", 8);
    put(message, 32, 1'000'000, 4);
    return message;
}

template <std::size_t Size>
std::vector<std::uint8_t> mold(
    std::uint64_t sequence,
    const std::array<std::uint8_t, Size>& message) {
    std::vector<std::uint8_t> packet(net::mold_header_size + 2 + Size);
    std::memcpy(packet.data(), "TESTSESS01", 10);
    assert(lob::wire::write_u64(packet, net::mold_sequence_offset, sequence));
    assert(lob::wire::write_u16(packet, net::mold_count_offset, 1));
    assert(lob::wire::write_u16(packet, net::mold_header_size, Size));
    std::memcpy(packet.data() + net::mold_header_size + 2,
                message.data(), message.size());
    return packet;
}

void test_nasdaq_selection_and_opaque_order_id() {
    net::NullGapRecoveryClient recovery;
    LobEngine engine(32, 64);
    protocol::StockDirectory directory;
    IngestionPipeline::ProfilingConfig config;
    config.adapter = IngestionPipeline::AdapterKind::NASDAQ_ITCH50;
    config.expected_session = "TESTSESS01";
    config.print_final_report = false;
    config.report_stream = nullptr;
    IngestionPipeline pipeline(recovery, engine, directory, config);

    const auto directory_packet = mold(1, directory_message());
    assert(pipeline.process_mold_packet(
        directory_packet.data(), directory_packet.size()));
    assert(pipeline.stats().itch_messages_decoded == 1);
    assert(directory.find(7) != nullptr);

    const auto add_packet = mold(2, huge_add_message());
    assert(pipeline.process_mold_packet(add_packet.data(), add_packet.size()));
    assert(pipeline.stats().itch_messages_decoded == 2);
    assert(pipeline.stats().transitions_rejected == 0);
    assert(pipeline.stats().quarantine_events == 0);
    assert(engine.validity() != lob::domain::StateValidity::Quarantined);
    assert(engine.get_order_shares(9'000'000'000ULL) == 100);
    assert(engine.order_map_capacity() == 64);
}

void test_invalid_endpoint_configuration_rejected() {
    net::NullGapRecoveryClient recovery;
    LobEngine engine(32, 64);
    protocol::StockDirectory directory;
    IngestionPipeline::ProfilingConfig config;
    config.expected_source_ipv4 = "999.1.1.1";
    bool rejected = false;
    try {
        IngestionPipeline pipeline(recovery, engine, directory, config);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    assert(rejected);
}

}  // namespace

int main() {
    test_nasdaq_selection_and_opaque_order_id();
    test_invalid_endpoint_configuration_rejected();
    std::cout << "Nasdaq ingestion selection tests passed\n";
    return 0;
}
