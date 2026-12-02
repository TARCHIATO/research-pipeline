#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "MappedFile.h"

class PcapReader final {
public:
    enum class ByteOrder : std::uint8_t { LittleEndian, BigEndian };
    enum class TimestampResolution : std::uint8_t { Microseconds, Nanoseconds };

    static constexpr std::size_t global_header_size = 24;
    static constexpr std::size_t packet_header_size = 16;
    static constexpr std::uint32_t ethernet_link_type = 1;

    explicit PcapReader(const std::string& filepath);

    PcapReader(const PcapReader&) = delete;
    PcapReader& operator=(const PcapReader&) = delete;

    // Returns false only at an exact record boundary at end of file. Invalid
    // global headers, truncated records, and inconsistent lengths throw.
    bool get_next_packet(
        const std::uint8_t*& payload,
        std::uint32_t& captured_length,
        std::uint64_t& timestamp_ns);

    [[nodiscard]] ByteOrder byte_order() const noexcept { return byte_order_; }
    [[nodiscard]] TimestampResolution timestamp_resolution() const noexcept {
        return timestamp_resolution_;
    }
    [[nodiscard]] std::uint32_t snap_length() const noexcept { return snap_length_; }
    [[nodiscard]] std::uint32_t link_type() const noexcept { return link_type_; }
    [[nodiscard]] std::uint32_t last_original_length() const noexcept {
        return last_original_length_;
    }

private:
    [[nodiscard]] std::uint16_t read_u16(std::size_t offset) const noexcept;
    [[nodiscard]] std::uint32_t read_u32(std::size_t offset) const noexcept;

    MappedFile mapped_file_;
    std::size_t current_offset_ = 0;
    ByteOrder byte_order_ = ByteOrder::LittleEndian;
    TimestampResolution timestamp_resolution_ = TimestampResolution::Microseconds;
    std::uint32_t snap_length_ = 0;
    std::uint32_t link_type_ = 0;
    std::uint32_t last_original_length_ = 0;
};
