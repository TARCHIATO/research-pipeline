#ifndef ENDIAN_UTILS_H
#define ENDIAN_UTILS_H

#include <cstdint>
#include <cstring>
#include <type_traits>

// Endianness conversion utils using compiler intrinsics
// GCC/Clang optimize these built-ins into a single CPU byte-swap instruction when supported by the target architecture

inline uint16_t bswap_16(uint16_t val) {
    return __builtin_bswap16(val);
}

inline uint32_t bswap_32(uint32_t val) {
    return __builtin_bswap32(val);
}

inline uint64_t bswap_64(uint64_t val) {
    return __builtin_bswap64(val);
}

// Wire data and packed protocol fields are not guaranteed to be naturally
// aligned.  Copying through memcpy is optimized to the same load on targets
// where unaligned access is safe, while remaining correct on ARM and other
// strict-alignment architectures.
template <typename T>
inline T load_unaligned(const void* address) noexcept {
    static_assert(std::is_trivially_copyable_v<T>);
    T value{};
    std::memcpy(&value, address, sizeof(value));
    return value;
}

#endif
