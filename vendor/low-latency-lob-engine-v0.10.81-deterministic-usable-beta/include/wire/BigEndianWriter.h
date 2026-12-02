#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace lob::wire {

using MutableBytes = std::span<std::uint8_t>;

[[nodiscard]] constexpr bool write_unsigned(
    MutableBytes bytes,
    std::size_t offset,
    std::size_t width,
    std::uint64_t value) noexcept {
    if (width == 0 || width > sizeof(value) || offset > bytes.size() ||
        width > bytes.size() - offset ||
        (width < sizeof(value) && value >= (std::uint64_t{1} << (width * 8U)))) {
        return false;
    }
    for (std::size_t index = 0; index < width; ++index) {
        bytes[offset + width - 1 - index] = static_cast<std::uint8_t>(value);
        value >>= 8U;
    }
    return true;
}

[[nodiscard]] constexpr bool write_u16(
    MutableBytes bytes, std::size_t offset, std::uint16_t value) noexcept {
    return write_unsigned(bytes, offset, 2, value);
}

[[nodiscard]] constexpr bool write_u32(
    MutableBytes bytes, std::size_t offset, std::uint32_t value) noexcept {
    return write_unsigned(bytes, offset, 4, value);
}

[[nodiscard]] constexpr bool write_u48(
    MutableBytes bytes, std::size_t offset, std::uint64_t value) noexcept {
    return write_unsigned(bytes, offset, 6, value);
}

[[nodiscard]] constexpr bool write_u64(
    MutableBytes bytes, std::size_t offset, std::uint64_t value) noexcept {
    return write_unsigned(bytes, offset, 8, value);
}

}  // namespace lob::wire
