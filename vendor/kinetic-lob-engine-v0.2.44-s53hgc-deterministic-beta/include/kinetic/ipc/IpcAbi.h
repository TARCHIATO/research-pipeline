#pragma once

#include "kinetic/contract/CanonicalRecord.h"
#include "kinetic/contract/ControlRecord.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace kinetic::ipc {

inline constexpr std::uint32_t kIpcMagic = 0x4B495043U;  // "KIPC"
inline constexpr std::uint16_t kIpcVersion = 1U;
inline constexpr std::uint32_t kLittleEndianMarker = 0x01020304U;
inline constexpr std::size_t kIpcCacheLine = 64U;

enum class IpcAbiStatus : std::uint8_t {
    Valid = 0,
    InvalidMagic = 1,
    UnsupportedVersion = 2,
    InvalidHeaderSize = 3,
    InvalidEndian = 4,
    InvalidRecordSize = 5,
    InvalidCapacity = 6,
    InvalidOffset = 7,
    RegionTooSmall = 8,
    BadChecksum = 9,
};

struct alignas(64) IpcAbiHeader final {
    std::uint32_t magic{kIpcMagic};
    std::uint16_t version{kIpcVersion};
    std::uint16_t header_bytes{};
    std::uint16_t schema_version{};
    std::uint16_t reserved0{};
    std::uint32_t data_record_bytes{};
    std::uint32_t control_record_bytes{};
    std::uint32_t data_capacity{};
    std::uint32_t control_capacity{};
    std::uint64_t data_offset{};
    std::uint64_t control_offset{};
    std::uint64_t total_size{};
    std::uint64_t session_id{};
    std::uint64_t generation{};
    std::uint32_t endian_marker{kLittleEndianMarker};
    std::uint32_t flags{};
    std::uint32_t header_checksum{};
    std::array<std::byte, 44U> reserved{};
};

static_assert(sizeof(IpcAbiHeader) == 128U);
static_assert(alignof(IpcAbiHeader) == 64U);
static_assert(offsetof(IpcAbiHeader, magic) == 0U);
static_assert(offsetof(IpcAbiHeader, data_offset) == 32U);
static_assert(offsetof(IpcAbiHeader, header_checksum) == 80U);

struct IpcRegionLayout final {
    bool valid{false};
    std::size_t total_size{};
    std::size_t data_offset{};
    std::size_t control_offset{};
};

[[nodiscard]] constexpr bool isPowerOfTwo(const std::size_t value) noexcept {
    return value > 1U && (value & (value - 1U)) == 0U;
}

[[nodiscard]] constexpr std::size_t alignUp(const std::size_t value,
                                             const std::size_t alignment) noexcept {
    const std::size_t remainder = value % alignment;
    return remainder == 0U ? value : value + alignment - remainder;
}

[[nodiscard]] inline IpcRegionLayout makeIpcRegionLayout(
    const std::size_t data_capacity, const std::size_t control_capacity) noexcept {
    IpcRegionLayout result{};
    if (!isPowerOfTwo(data_capacity) || !isPowerOfTwo(control_capacity) ||
        data_capacity > std::numeric_limits<std::uint32_t>::max() ||
        control_capacity > std::numeric_limits<std::uint32_t>::max()) {
        return result;
    }

    constexpr std::size_t data_record_bytes = sizeof(contract::CanonicalRecord);
    constexpr std::size_t control_record_bytes = sizeof(contract::ControlRecord);
    if (data_capacity > std::numeric_limits<std::size_t>::max() /
                            data_record_bytes ||
        control_capacity > std::numeric_limits<std::size_t>::max() /
                               control_record_bytes) {
        return result;
    }
    const std::size_t data_offset = alignUp(sizeof(IpcAbiHeader), kIpcCacheLine);
    const std::size_t data_bytes = data_capacity * data_record_bytes;
    if (data_offset > std::numeric_limits<std::size_t>::max() - data_bytes) {
        return result;
    }
    const std::size_t control_offset =
        alignUp(data_offset + data_bytes, kIpcCacheLine);
    const std::size_t control_bytes = control_capacity * control_record_bytes;
    if (control_offset > std::numeric_limits<std::size_t>::max() - control_bytes) {
        return result;
    }
    result.valid = true;
    result.data_offset = data_offset;
    result.control_offset = control_offset;
    result.total_size = control_offset + control_bytes;
    return result;
}

[[nodiscard]] inline std::uint32_t ipcHeaderChecksum(
    const IpcAbiHeader& header) noexcept {
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(&header);
    constexpr std::size_t checksum_offset = offsetof(IpcAbiHeader, header_checksum);
    constexpr std::size_t checksum_end = checksum_offset + sizeof(header.header_checksum);
    std::uint32_t hash = 2166136261U;
    for (std::size_t index = 0U; index < sizeof(IpcAbiHeader); ++index) {
        if (index >= checksum_offset && index < checksum_end) {
            continue;
        }
        hash ^= bytes[index];
        hash *= 16777619U;
    }
    return hash;
}

[[nodiscard]] inline bool initializeIpcHeader(
    IpcAbiHeader& header, const std::uint64_t session_id,
    const std::uint64_t generation, const std::size_t data_capacity,
    const std::size_t control_capacity) noexcept {
    const IpcRegionLayout layout =
        makeIpcRegionLayout(data_capacity, control_capacity);
    if (!layout.valid) {
        return false;
    }
    header = IpcAbiHeader{};
    header.header_bytes = static_cast<std::uint16_t>(sizeof(IpcAbiHeader));
    header.schema_version = contract::kSchemaVersion;
    header.data_record_bytes = sizeof(contract::CanonicalRecord);
    header.control_record_bytes = sizeof(contract::ControlRecord);
    header.data_capacity = static_cast<std::uint32_t>(data_capacity);
    header.control_capacity = static_cast<std::uint32_t>(control_capacity);
    header.data_offset = layout.data_offset;
    header.control_offset = layout.control_offset;
    header.total_size = layout.total_size;
    header.session_id = session_id;
    header.generation = generation;
    header.header_checksum = ipcHeaderChecksum(header);
    return true;
}

[[nodiscard]] inline IpcAbiStatus validateIpcHeader(
    const IpcAbiHeader& header, const std::size_t mapped_region_size) noexcept {
    if (header.magic != kIpcMagic) {
        return IpcAbiStatus::InvalidMagic;
    }
    if (header.version != kIpcVersion) {
        return IpcAbiStatus::UnsupportedVersion;
    }
    if (header.header_bytes != sizeof(IpcAbiHeader)) {
        return IpcAbiStatus::InvalidHeaderSize;
    }
    if (header.endian_marker != kLittleEndianMarker) {
        return IpcAbiStatus::InvalidEndian;
    }
    if (header.schema_version != contract::kSchemaVersion ||
        header.data_record_bytes != sizeof(contract::CanonicalRecord) ||
        header.control_record_bytes != sizeof(contract::ControlRecord)) {
        return IpcAbiStatus::InvalidRecordSize;
    }
    const IpcRegionLayout layout = makeIpcRegionLayout(
        header.data_capacity, header.control_capacity);
    if (!layout.valid) {
        return IpcAbiStatus::InvalidCapacity;
    }
    if (header.data_offset != layout.data_offset ||
        header.control_offset != layout.control_offset ||
        header.total_size != layout.total_size ||
        header.data_offset < sizeof(IpcAbiHeader) ||
        header.control_offset < header.data_offset) {
        return IpcAbiStatus::InvalidOffset;
    }
    if (header.total_size > mapped_region_size) {
        return IpcAbiStatus::RegionTooSmall;
    }
    if (header.header_checksum != ipcHeaderChecksum(header)) {
        return IpcAbiStatus::BadChecksum;
    }
    return IpcAbiStatus::Valid;
}

}  // namespace kinetic::ipc
