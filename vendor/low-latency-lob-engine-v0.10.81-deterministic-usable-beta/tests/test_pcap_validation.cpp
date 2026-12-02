#include <cassert>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "io/PcapReader.h"

namespace {

struct GlobalOptions final {
    bool little_endian = true;
    bool nanoseconds = false;
    std::uint16_t major = 2;
    std::uint16_t minor = 4;
    std::uint32_t reserved_one = 0;
    std::uint32_t reserved_two = 0;
    std::uint32_t snap_length = 65'535;
    std::uint32_t link_type = 1;
};

void append_u16(
    std::vector<std::uint8_t>& bytes, std::uint16_t value, bool little) {
    if (little) {
        bytes.push_back(static_cast<std::uint8_t>(value));
        bytes.push_back(static_cast<std::uint8_t>(value >> 8U));
    } else {
        bytes.push_back(static_cast<std::uint8_t>(value >> 8U));
        bytes.push_back(static_cast<std::uint8_t>(value));
    }
}

void append_u32(
    std::vector<std::uint8_t>& bytes, std::uint32_t value, bool little) {
    for (int index = 0; index < 4; ++index) {
        const int shift = (little ? index : 3 - index) * 8;
        bytes.push_back(static_cast<std::uint8_t>(value >> shift));
    }
}

std::vector<std::uint8_t> global_header(const GlobalOptions& options = {}) {
    std::vector<std::uint8_t> bytes;
    if (options.little_endian) {
        bytes = options.nanoseconds
            ? std::vector<std::uint8_t>{0x4d, 0x3c, 0xb2, 0xa1}
            : std::vector<std::uint8_t>{0xd4, 0xc3, 0xb2, 0xa1};
    } else {
        bytes = options.nanoseconds
            ? std::vector<std::uint8_t>{0xa1, 0xb2, 0x3c, 0x4d}
            : std::vector<std::uint8_t>{0xa1, 0xb2, 0xc3, 0xd4};
    }
    append_u16(bytes, options.major, options.little_endian);
    append_u16(bytes, options.minor, options.little_endian);
    append_u32(bytes, options.reserved_one, options.little_endian);
    append_u32(bytes, options.reserved_two, options.little_endian);
    append_u32(bytes, options.snap_length, options.little_endian);
    append_u32(bytes, options.link_type, options.little_endian);
    assert(bytes.size() == PcapReader::global_header_size);
    return bytes;
}

void append_record(
    std::vector<std::uint8_t>& bytes,
    bool little,
    std::uint32_t seconds,
    std::uint32_t fraction,
    std::uint32_t included,
    std::uint32_t original,
    std::initializer_list<std::uint8_t> payload) {
    append_u32(bytes, seconds, little);
    append_u32(bytes, fraction, little);
    append_u32(bytes, included, little);
    append_u32(bytes, original, little);
    bytes.insert(bytes.end(), payload);
}

class TempCapture final {
public:
    explicit TempCapture(const std::vector<std::uint8_t>& bytes) {
        static std::uint64_t counter = 0;
        const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
        path_ = std::filesystem::temp_directory_path() /
            ("lob_pcap_validation_" + std::to_string(nonce) + "_" +
             std::to_string(counter++) + ".pcap");
        std::ofstream output(path_, std::ios::binary);
        output.write(reinterpret_cast<const char*>(bytes.data()),
                     static_cast<std::streamsize>(bytes.size()));
        if (!output) throw std::runtime_error("could not create PCAP fixture");
    }

    ~TempCapture() { std::filesystem::remove(path_); }
    [[nodiscard]] const std::filesystem::path& path() const { return path_; }

private:
    std::filesystem::path path_;
};

void expect_global_rejection(const GlobalOptions& options) {
    const TempCapture capture(global_header(options));
    bool rejected = false;
    try {
        PcapReader reader(capture.path().string());
    } catch (const std::runtime_error&) {
        rejected = true;
    }
    assert(rejected);
}

void expect_record_rejection(std::vector<std::uint8_t> bytes) {
    const TempCapture capture(bytes);
    PcapReader reader(capture.path().string());
    const std::uint8_t* payload = nullptr;
    std::uint32_t length = 0;
    std::uint64_t timestamp = 0;
    bool rejected = false;
    try {
        (void)reader.get_next_packet(payload, length, timestamp);
    } catch (const std::runtime_error&) {
        rejected = true;
    }
    assert(rejected);
}

void test_byte_orders_and_timestamp_resolution() {
    auto little = global_header(GlobalOptions{.snap_length = 64});
    append_record(little, true, 2, 345'678, 3, 5, {1, 2, 3});
    const TempCapture little_capture(little);
    PcapReader little_reader(little_capture.path().string());
    const std::uint8_t* payload = nullptr;
    std::uint32_t length = 0;
    std::uint64_t timestamp = 0;
    assert(little_reader.get_next_packet(payload, length, timestamp));
    assert(length == 3 && payload[0] == 1 && payload[2] == 3);
    assert(timestamp == 2'345'678'000ULL);
    assert(little_reader.last_original_length() == 5);
    assert(little_reader.timestamp_resolution() ==
           PcapReader::TimestampResolution::Microseconds);
    assert(!little_reader.get_next_packet(payload, length, timestamp));
    assert(payload == nullptr && length == 0 && timestamp == 0);

    GlobalOptions big_options;
    big_options.little_endian = false;
    big_options.nanoseconds = true;
    big_options.snap_length = 64;
    auto big = global_header(big_options);
    append_record(big, false, 3, 987'654'321, 2, 2, {9, 8});
    const TempCapture big_capture(big);
    PcapReader big_reader(big_capture.path().string());
    assert(big_reader.get_next_packet(payload, length, timestamp));
    assert(timestamp == 3'987'654'321ULL && length == 2 && payload[1] == 8);
    assert(big_reader.byte_order() == PcapReader::ByteOrder::BigEndian);
    assert(big_reader.timestamp_resolution() ==
           PcapReader::TimestampResolution::Nanoseconds);
}

void test_global_header_rejections() {
    auto bad_magic = global_header();
    bad_magic[0] = 0;
    const TempCapture capture(bad_magic);
    bool rejected = false;
    try { PcapReader reader(capture.path().string()); }
    catch (const std::runtime_error&) { rejected = true; }
    assert(rejected);

    GlobalOptions options;
    options.major = 3; expect_global_rejection(options);
    options = {}; options.reserved_one = 1; expect_global_rejection(options);
    options = {}; options.snap_length = 0; expect_global_rejection(options);
    options = {}; options.link_type = 101; expect_global_rejection(options);

    const TempCapture truncated(std::vector<std::uint8_t>(23));
    rejected = false;
    try { PcapReader reader(truncated.path().string()); }
    catch (const std::runtime_error&) { rejected = true; }
    assert(rejected);
}

void test_packet_record_rejections() {
    auto bytes = global_header();
    bytes.push_back(0);
    expect_record_rejection(bytes);

    bytes = global_header();
    append_record(bytes, true, 1, 0, 4, 4, {1, 2});
    expect_record_rejection(bytes);

    bytes = global_header(GlobalOptions{.snap_length = 2});
    append_record(bytes, true, 1, 0, 3, 3, {1, 2, 3});
    expect_record_rejection(bytes);

    bytes = global_header();
    append_record(bytes, true, 1, 0, 3, 2, {1, 2, 3});
    expect_record_rejection(bytes);

    bytes = global_header();
    append_record(bytes, true, 1, 1'000'000, 1, 1, {1});
    expect_record_rejection(bytes);
}

}  // namespace

int main() {
    test_byte_orders_and_timestamp_resolution();
    test_global_header_rejections();
    test_packet_record_rejections();
    std::cout << "Classic PCAP validation tests passed\n";
    return 0;
}
