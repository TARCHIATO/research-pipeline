#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace lob::wire {

using Bytes = std::span<const std::uint8_t>;

[[nodiscard]] constexpr bool contains(
    Bytes bytes, std::size_t offset, std::size_t width) noexcept {
    return offset <= bytes.size() && width <= bytes.size() - offset;
}

// Reads an unsigned big-endian integer of any protocol width from one to
// eight bytes. Byte-wise assembly is alignment-safe and is optimized into
// native loads and swaps for fixed-width callers.
[[nodiscard]] constexpr std::optional<std::uint64_t> read_unsigned(
    Bytes bytes, std::size_t offset, std::size_t width) noexcept {
    if (width == 0 || width > sizeof(std::uint64_t) ||
        !contains(bytes, offset, width)) {
        return std::nullopt;
    }

    std::uint64_t value = 0;
    for (std::size_t index = 0; index < width; ++index) {
        value = (value << 8U) | bytes[offset + index];
    }
    return value;
}

[[nodiscard]] constexpr std::optional<std::uint8_t> read_u8(
    Bytes bytes, std::size_t offset) noexcept {
    const auto value = read_unsigned(bytes, offset, 1);
    return value ? std::optional<std::uint8_t>{static_cast<std::uint8_t>(*value)}
                 : std::nullopt;
}

[[nodiscard]] constexpr std::optional<std::uint16_t> read_u16(
    Bytes bytes, std::size_t offset) noexcept {
    const auto value = read_unsigned(bytes, offset, 2);
    return value ? std::optional<std::uint16_t>{static_cast<std::uint16_t>(*value)}
                 : std::nullopt;
}

[[nodiscard]] constexpr std::optional<std::uint32_t> read_u32(
    Bytes bytes, std::size_t offset) noexcept {
    const auto value = read_unsigned(bytes, offset, 4);
    return value ? std::optional<std::uint32_t>{static_cast<std::uint32_t>(*value)}
                 : std::nullopt;
}

[[nodiscard]] constexpr std::optional<std::uint64_t> read_u48(
    Bytes bytes, std::size_t offset) noexcept {
    return read_unsigned(bytes, offset, 6);
}

[[nodiscard]] constexpr std::optional<std::uint64_t> read_u64(
    Bytes bytes, std::size_t offset) noexcept {
    return read_unsigned(bytes, offset, 8);
}

[[nodiscard]] constexpr std::optional<Bytes> read_bytes(
    Bytes bytes, std::size_t offset, std::size_t width) noexcept {
    if (!contains(bytes, offset, width)) return std::nullopt;
    return bytes.subspan(offset, width);
}

}  // namespace lob::wire
