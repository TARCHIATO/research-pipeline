#pragma once
#include "research/contracts.hpp"
#include <array>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>

namespace research::provenance {
using Digest = std::array<std::uint8_t, 32>;
// FIPS 180-4 SHA-256. This is an integrity component, not a certified crypto
// module, authentication mechanism or access-control boundary.
class Sha256 final {
    std::array<std::uint32_t, 8> state_{0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
                                        0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U};
    std::array<std::uint8_t, 64> block_{};
    std::uint64_t bytes_{};
    std::size_t used_{};
    void compress() noexcept;

  public:
    [[nodiscard]] Status update(std::span<const std::uint8_t>) noexcept;
    [[nodiscard]] Digest finish() const noexcept;
};
[[nodiscard]] Digest sha256(std::string_view) noexcept;
[[nodiscard]] std::string hex(Digest);
} // namespace research::provenance
