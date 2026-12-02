#include "io/PcapReader.h"

#include <array>
#include <cstring>
#include <stdexcept>

#include "core/MethodTrace.h"

namespace {

constexpr std::array<std::uint8_t, 4> little_micro{0xd4, 0xc3, 0xb2, 0xa1};
constexpr std::array<std::uint8_t, 4> big_micro{0xa1, 0xb2, 0xc3, 0xd4};
constexpr std::array<std::uint8_t, 4> little_nano{0x4d, 0x3c, 0xb2, 0xa1};
constexpr std::array<std::uint8_t, 4> big_nano{0xa1, 0xb2, 0x3c, 0x4d};

[[noreturn]] void invalid_pcap(const char* reason) {
    throw std::runtime_error(std::string{"Invalid PCAP: "} + reason);
}

}  // namespace

PcapReader::PcapReader(const std::string& filepath) : mapped_file_(filepath) {
    METHOD_TRACE("PcapReader::PcapReader");
    if (!mapped_file_.open()) {
        throw std::runtime_error("Unable to memory-map PCAP file: " + filepath);
    }
    if (mapped_file_.size() < global_header_size) {
        invalid_pcap("truncated global header");
    }

    const auto* bytes = static_cast<const std::uint8_t*>(mapped_file_.data());
    if (std::memcmp(bytes, little_micro.data(), little_micro.size()) == 0) {
        byte_order_ = ByteOrder::LittleEndian;
        timestamp_resolution_ = TimestampResolution::Microseconds;
    } else if (std::memcmp(bytes, big_micro.data(), big_micro.size()) == 0) {
        byte_order_ = ByteOrder::BigEndian;
        timestamp_resolution_ = TimestampResolution::Microseconds;
    } else if (std::memcmp(bytes, little_nano.data(), little_nano.size()) == 0) {
        byte_order_ = ByteOrder::LittleEndian;
        timestamp_resolution_ = TimestampResolution::Nanoseconds;
    } else if (std::memcmp(bytes, big_nano.data(), big_nano.size()) == 0) {
        byte_order_ = ByteOrder::BigEndian;
        timestamp_resolution_ = TimestampResolution::Nanoseconds;
    } else {
        invalid_pcap("unsupported magic");
    }

    if (read_u16(4) != 2 || read_u16(6) != 4) {
        invalid_pcap("unsupported version");
    }
    if (read_u32(8) != 0 || read_u32(12) != 0) {
        invalid_pcap("non-zero reserved fields");
    }
    snap_length_ = read_u32(16);
    link_type_ = read_u32(20);
    if (snap_length_ == 0) invalid_pcap("zero snap length");
    if (link_type_ != ethernet_link_type) {
        invalid_pcap("unsupported link type");
    }
    current_offset_ = global_header_size;
}

std::uint16_t PcapReader::read_u16(std::size_t offset) const noexcept {
    const auto* bytes = static_cast<const std::uint8_t*>(mapped_file_.data()) + offset;
    if (byte_order_ == ByteOrder::LittleEndian) {
        return static_cast<std::uint16_t>(bytes[0]) |
               static_cast<std::uint16_t>(bytes[1]) << 8U;
    }
    return static_cast<std::uint16_t>(bytes[0]) << 8U |
           static_cast<std::uint16_t>(bytes[1]);
}

std::uint32_t PcapReader::read_u32(std::size_t offset) const noexcept {
    const auto* bytes = static_cast<const std::uint8_t*>(mapped_file_.data()) + offset;
    std::uint32_t value = 0;
    if (byte_order_ == ByteOrder::LittleEndian) {
        for (int index = 3; index >= 0; --index) {
            value = (value << 8U) | bytes[index];
        }
    } else {
        for (int index = 0; index < 4; ++index) {
            value = (value << 8U) | bytes[index];
        }
    }
    return value;
}

bool PcapReader::get_next_packet(
    const std::uint8_t*& payload,
    std::uint32_t& captured_length,
    std::uint64_t& timestamp_ns) {
    METHOD_TRACE("PcapReader::get_next_packet");
    payload = nullptr;
    captured_length = 0;
    timestamp_ns = 0;

    const std::size_t file_size = mapped_file_.size();
    if (current_offset_ == file_size) return false;
    if (current_offset_ > file_size ||
        packet_header_size > file_size - current_offset_) {
        invalid_pcap("truncated packet header");
    }

    const std::uint32_t seconds = read_u32(current_offset_);
    const std::uint32_t fraction = read_u32(current_offset_ + 4);
    const std::uint32_t included = read_u32(current_offset_ + 8);
    const std::uint32_t original = read_u32(current_offset_ + 12);
    const std::uint32_t fraction_limit =
        timestamp_resolution_ == TimestampResolution::Microseconds
        ? 1'000'000U : 1'000'000'000U;
    if (fraction >= fraction_limit) invalid_pcap("invalid timestamp fraction");
    if (included > snap_length_) invalid_pcap("captured length exceeds snap length");
    if (included > original) invalid_pcap("captured length exceeds original length");

    const std::size_t payload_offset = current_offset_ + packet_header_size;
    if (included > file_size - payload_offset) {
        invalid_pcap("truncated packet data");
    }

    const auto* base = static_cast<const std::uint8_t*>(mapped_file_.data());
    payload = base + payload_offset;
    captured_length = included;
    last_original_length_ = original;
    timestamp_ns = static_cast<std::uint64_t>(seconds) * 1'000'000'000ULL +
        (timestamp_resolution_ == TimestampResolution::Microseconds
             ? static_cast<std::uint64_t>(fraction) * 1'000ULL
             : fraction);
    current_offset_ = payload_offset + included;
    return true;
}
