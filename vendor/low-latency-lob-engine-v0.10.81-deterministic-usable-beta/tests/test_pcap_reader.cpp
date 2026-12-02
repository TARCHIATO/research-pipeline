#include <iostream>
#include <cassert>
#include <chrono>
#include <stdexcept>
#include "../include/io/PcapReader.h"

// Verify that invalid input paths are rejected during reader initialization
// The constructor is expected to fail fast rather than creating an invalid reader state
void test_file_not_found() {
    std::cout << "[TEST] test_file_not_found";
    bool caught_exception = false;
    (void)caught_exception;

    try {
        PcapReader reader("data/file_that_does_not_exist.pcap");
    }
    catch (const std::runtime_error& e) {
        caught_exception = true;
    }

    assert(caught_exception && "The reader should throw an exception if the file does not exist");
    std::cout << "PASSED\n";
}

// Validate the complete sequential traversal of a PCAP capture
//
// This test focuses on the reader contract:
// - every returned packet must expose a valid payload pointer
// - packet boundaries must remain consistent while advancing through the file
// - the parser must terminate cleanly at the end of the capture
void test_valid_pcap_parsing(const std::string& filepath) {
    std::cout << "[TEST] test_valid_pcap_parsing";

    PcapReader reader(filepath);

    const uint8_t* payload = nullptr;
    uint32_t length = 0;
    uint64_t timestamp = 0;
    size_t packet_count = 0;
    (void)packet_count;

    uint64_t total_bytes = 0;

    // Sequentially consume the capture until no more complete packets are available
    while (reader.get_next_packet(payload, length, timestamp)) {
        // The reader exposes zero-copy payload access directly from the mapped region
        assert(payload != nullptr && "The payload pointer should never be null");

        // Empty packets are not expected in the generated test capture
        assert(length > 0 && "A PCAP packet should not have a payload size of zero bytes");

        packet_count++;
        total_bytes += length;
    }

    // Ensure that the capture contains actual packet data
    assert(packet_count > 0 && "The PCAP file should not be empty");

    std::cout << "PASSED (" << packet_count << " packets read, "
        << (total_bytes / 1024 / 1024) << " MB of payload)\n";
}

// Benchmark the cost of mapping the file and sequentially parsing all packets
//
// This is not a latency benchmark at packet level:
// It measures the throughput of the complete read path, including memory traversal and header parsing
void benchmark_pcap_reader(const std::string& filepath) {
    std::cout << "[BENCHMARK] Starting throughput test on " << filepath << "...\n";

    // Measure the initialization cost of the memory-mapped backend
    auto start_mmap = std::chrono::high_resolution_clock::now();
    PcapReader reader(filepath);
    auto end_mmap = std::chrono::high_resolution_clock::now();

    const uint8_t* payload = nullptr;
    uint32_t length = 0;
    uint64_t timestamp = 0;
    size_t packet_count = 0;
    uint64_t total_bytes = 0;
    (void)packet_count;

    // Measure sequential packet traversal throughput
    auto start_read = std::chrono::high_resolution_clock::now();

    while (reader.get_next_packet(payload, length, timestamp)) {
        packet_count++;
        total_bytes += length;
    }

    auto end_read = std::chrono::high_resolution_clock::now();

    std::chrono::duration<double, std::milli> mmap_duration = end_mmap - start_mmap;
    std::chrono::duration<double> read_duration = end_read - start_read;

    double total_mb = static_cast<double>(total_bytes) / (1024 * 1024);
    double throughput = (read_duration.count() > 0) ? (total_mb / read_duration.count()) : 0;

    std::cout << "----------------------------------------\n";
    std::cout << "Memory mapping time       : " << mmap_duration.count() << " ms\n";
    std::cout << "Complete read time        : " << read_duration.count() << " seconds\n";
    std::cout << "Total data processed      : " << total_mb << " MB\n";
    std::cout << "Processing throughput     : " << throughput << " MB/s\n";
    std::cout << "----------------------------------------\n";
}

int main(int argc, char** argv) {
    // Test capture used for functional validation and performance measurements
    std::string test_filepath = argc > 1 ? argv[1] : "data/sample.pcap";

    try {
        std::cout << "=== Starting IO test suite ===\n";

        test_file_not_found();
        test_valid_pcap_parsing(test_filepath);
        benchmark_pcap_reader(test_filepath);

        std::cout << "=== All tests completed successfully ===\n";
    }
    catch (const std::exception& e) {
        std::cerr << "FATAL ERROR DURING TEST EXECUTION: " << e.what() << '\n';
        return 1;
    }

    return 0;
}
