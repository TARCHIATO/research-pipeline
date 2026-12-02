#ifndef CORE_STATE_DIGEST_H
#define CORE_STATE_DIGEST_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

#include "utils/Sha256.h"

namespace core {

struct StateDigest final {
    static constexpr std::uint32_t schema_version = 5;
    std::array<std::uint8_t, 32> bytes{};

    [[nodiscard]] std::string hex() const {
        static constexpr char digits[] = "0123456789abcdef";
        std::string result(bytes.size() * 2, '0');
        for (std::size_t index = 0; index < bytes.size(); ++index) {
            result[index * 2] = digits[bytes[index] >> 4];
            result[index * 2 + 1] = digits[bytes[index] & 0x0f];
        }
        return result;
    }

    friend bool operator==(const StateDigest&, const StateDigest&) = default;
};

class StateDigestBuilder final {
public:
    void bytes(const void* data, std::size_t size) noexcept {
        hash_.update(data, size);
    }

    void u8(std::uint8_t value) noexcept { bytes(&value, sizeof(value)); }

    void u16(std::uint16_t value) noexcept {
        const std::array<std::uint8_t, 2> encoded{
            static_cast<std::uint8_t>(value >> 8),
            static_cast<std::uint8_t>(value),
        };
        bytes(encoded.data(), encoded.size());
    }

    void u32(std::uint32_t value) noexcept {
        for (int shift = 24; shift >= 0; shift -= 8) {
            u8(static_cast<std::uint8_t>(value >> shift));
        }
    }

    void u64(std::uint64_t value) noexcept {
        for (int shift = 56; shift >= 0; shift -= 8) {
            u8(static_cast<std::uint8_t>(value >> shift));
        }
    }

    [[nodiscard]] StateDigest finish() const noexcept { return {hash_.finish()}; }

private:
    lob::utils::Sha256 hash_;
};

}  // namespace core

#endif
