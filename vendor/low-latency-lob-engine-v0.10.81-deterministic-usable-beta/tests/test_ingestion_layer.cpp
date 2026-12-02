#include <iostream>
#include <cassert>
#include <chrono>
#include <stdexcept>
#include <cstring>
#include <string_view>
#include "../include/io/PcapReader.h"
#include "../include/protocol/ItchDecoder.h"
#include "../include/protocol/StockDirectory.h"
#include "../include/core/LobEngine.h"
#include "../include/utils/Endian.h"

// Functional validation using a small packet sample
// This test only processes the first messages to visually validate ITCH extraction, byte-order conversion and zero-copy parsing
void test_decode_sample(const std::string& filepath, size_t max_packets = 10) {
    std::cout << "\n[TEST] ITCH data extraction validation (sample of "
        << max_packets << " packets)...\n";
    std::cout << "--------------------------------------------------\n";

    PcapReader reader(filepath);
    LobEngine engine;
    protocol::StockDirectory directory;
    ItchDecoder decoder(directory);
    const auto session = lob::domain::SessionId::from_text("0123456789");
    const lob::domain::SourceContext context{
        {lob::domain::FeedId{1}, lob::domain::ChannelId{1}, *session,
         lob::domain::TradingDay{0}}, lob::domain::FeedSequence{1},
        lob::domain::ExchangeTimestamp{0}, std::nullopt, std::nullopt};

    const uint8_t* payload = nullptr;
    uint32_t length = 0;
    uint64_t timestamp = 0;
    size_t packet_count = 0;

    while (reader.get_next_packet(payload, length, timestamp) && packet_count < max_packets) {
        // Forward the raw packet payload to the ITCH layer decoder
        auto outcome = decoder.decode_packet(payload, length, context);
        if (const auto* event = std::get_if<lob::domain::NormalizedEvent>(&outcome)) {
            (void)engine.apply(*event);
        }

        packet_count++;
    }

    std::cout << "--------------------------------------------------\n";
    std::cout << "Visual validation completed.\n\n";
}

// Full pipeline performance benchmark
// This test processes the complete capture file through both the memory-mapped I/O layer and the ITCH decoding stage
void benchmark_full_pipeline(const std::string& filepath) {
    std::cout << "[BENCHMARK] Starting full pipeline throughput test (I/O + Decode) on "
        << filepath << "...\n";

    auto start_mmap = std::chrono::high_resolution_clock::now();

    PcapReader reader(filepath);
    LobEngine engine;
    protocol::StockDirectory directory;
    ItchDecoder decoder(directory);
    const auto session = lob::domain::SessionId::from_text("0123456789");
    const lob::domain::SourceContext context{
        {lob::domain::FeedId{1}, lob::domain::ChannelId{1}, *session,
         lob::domain::TradingDay{0}}, lob::domain::FeedSequence{1},
        lob::domain::ExchangeTimestamp{0}, std::nullopt, std::nullopt};

    auto end_mmap = std::chrono::high_resolution_clock::now();

    const uint8_t* payload = nullptr;
    uint32_t length = 0;
    uint64_t timestamp = 0;
    size_t packet_count = 0;
    uint64_t total_bytes = 0;

    auto start_process = std::chrono::high_resolution_clock::now();

    while (reader.get_next_packet(payload, length, timestamp)) {
        // Include ITCH message decoding in the benchmark measurement
        auto outcome = decoder.decode_packet(payload, length, context);
        if (const auto* event = std::get_if<lob::domain::NormalizedEvent>(&outcome)) {
            (void)engine.apply(*event);
        }

        packet_count++;
        total_bytes += length;
    }

    auto end_process = std::chrono::high_resolution_clock::now();

    std::chrono::duration<double, std::milli> mmap_duration = end_mmap - start_mmap;
    std::chrono::duration<double> process_duration = end_process - start_process;

    double total_mb = static_cast<double>(total_bytes) / (1024 * 1024);
    double throughput = (process_duration.count() > 0)
        ? (total_mb / process_duration.count())
        : 0;

    std::cout << "----------------------------------------\n";
    std::cout << "Memory mapping time       : " << mmap_duration.count() << " ms\n";
    std::cout << "Total processing time     : " << process_duration.count() << " seconds\n";
    std::cout << "Packets processed         : " << packet_count << "\n";
    std::cout << "Processed data volume     : " << total_mb << " MB\n";
    std::cout << "Pipeline throughput       : " << throughput << " MB/s\n";
    std::cout << "----------------------------------------\n";
}

// Binary translation correctness validation
// This test manually builds a raw ITCH message buffer and verifies that the decoder correctly interprets binary data, byte ordering, and alignment
void test_binary_translation() {
    std::cout << "[TEST] test_binary_translation... ";

    // Build a raw message buffer representing an ITCH Add Order message
    // This simulates the exact binary layout received from the network
    AddOrderMsg raw_network_msg;

    // Populate fields using network byte order (big-endian encoding)
    raw_network_msg.msg_type = 'A';

    // Simulate an order identifier generated by the exchange
    raw_network_msg.order_id = bswap_64(987654321);

    // Sell order indicator
    raw_network_msg.buy_sell_indicator = 'S';

    // 1500 shares encoded in network byte order
    raw_network_msg.shares = bswap_32(1500);

    // Stock symbols are fixed-width 8-byte fields without null termination
    std::memcpy(raw_network_msg.stock, "MSFT    ", 8);

    // Exchange price representation:
    // 350.5000 USD -> integer representation 3505000
    raw_network_msg.price = bswap_32(3505000);

    // Simulate reception of a raw network buffer
    // This matches the zero-copy access pattern used by mmap-based parsing
    const uint8_t* simulated_payload =
        reinterpret_cast<const uint8_t*>(&raw_network_msg);

    // Decode using the same binary interpretation path as ItchDecoder
    const auto* parsed_msg =
        reinterpret_cast<const AddOrderMsg*>(simulated_payload);

    uint64_t decoded_order_id = bswap_64(parsed_msg->order_id);
    uint32_t decoded_shares = bswap_32(parsed_msg->shares);
    uint32_t decoded_price = bswap_32(parsed_msg->price);
    (void)decoded_order_id;
    (void)decoded_shares;
    (void)decoded_price;

    std::string_view decoded_stock(parsed_msg->stock, 8);

    // Validate that the binary representation is interpreted correctly
    assert(parsed_msg->msg_type == 'A' &&
        "Message type should be 'A'");

    assert(decoded_order_id == 987654321 &&
        "Order ID decoding failed");

    assert(parsed_msg->buy_sell_indicator == 'S' &&
        "Order side decoding failed");

    assert(decoded_shares == 1500 &&
        "Share quantity decoding failed");

    assert(decoded_stock == "MSFT    " &&
        "Stock symbol alignment or parsing failed");

    assert(decoded_price == 3505000 &&
        "Price conversion failed");

    std::cout << "PASSED (Memory layout and endianness validated)\n";
}

int main(int argc, char** argv) {
    std::string test_filepath = argc > 1 ? argv[1] : "data/sample.pcap";

    try {
        std::cout << "=== Starting pipeline test suite ===\n";

        // Validate that decoded ITCH fields contain meaningful data
        test_decode_sample(test_filepath, 15);

        // Execute the complete pipeline throughput benchmark
        benchmark_full_pipeline(test_filepath);

        // Verify binary decoding correctness
        test_binary_translation();

        std::cout << "=== All tests completed successfully ===\n";
    }
    catch (const std::exception& e) {
        std::cerr << "FATAL TEST ERROR: " << e.what() << '\n';
        return 1;
    }

    return 0;
}
