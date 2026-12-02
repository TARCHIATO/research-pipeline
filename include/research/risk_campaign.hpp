#pragma once
#include "research/risk_path.hpp"
#include <filesystem>
#include <string>
#include <string_view>
namespace research::risk_campaign {
inline constexpr std::size_t seed_count = 16, cases_per_seed = 48;
using Seeds = std::array<std::uint64_t, seed_count>;
enum class Role : std::uint8_t { public_fixture, reserved_synthetic };
struct Identity final {
    std::string source, build, executable;
};
struct Case final {
    std::uint64_t id{}, seed{};
    std::int64_t reference{2};
    int sign{1};
    unsigned family{};
    std::uint64_t latency{2};
};
struct Path final {
    std::array<risk_path::Node, 8> nodes{};
    std::size_t count{};
    Time end{};
};
[[nodiscard]] Result<Path> generate(const Case&, const Observation&,
                                    const risk_budget::Inputs&) noexcept;
[[nodiscard]] std::string protocol();
[[nodiscard]] std::string encode_seeds(const Seeds&);
[[nodiscard]] Result<Seeds> decode_seeds(std::string_view);
[[nodiscard]] std::string file_sha256(const std::filesystem::path&);
void prepare(const std::filesystem::path& new_directory, const Seeds&, Role);
// Freeze does not parse seeds or generate outcomes; source inventory is exact.
[[nodiscard]] std::string freeze(const std::filesystem::path&, const Identity&,
                                 std::string_view source_inventory);
void evaluate(const std::filesystem::path&, std::string_view external_commitment, const Identity&);
// Requires a complete, untampered first evaluation. Not another intact sample.
void replay(const std::filesystem::path&, std::string_view external_commitment, const Identity&,
            const std::filesystem::path& new_output);
} // namespace research::risk_campaign
