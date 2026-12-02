#pragma once
#include "research/contracts.hpp"
namespace research {
// Account/venue order identity stays stable; this identity versions only the
// market-data context used by quotes, decisions and analytical producers.
struct EpochRequest final {
    std::uint64_t id{}, source{};
    Identity account{}, previous{}, next{};
    std::uint64_t supersedes{};
    constexpr bool operator==(const EpochRequest&) const noexcept = default;
};
struct EpochCommit final {
    std::uint64_t id{}, source{};
    Identity account{};
    constexpr bool operator==(const EpochCommit&) const noexcept = default;
};
enum class EpochPhase : std::uint8_t { none, pending, committed, superseded };
struct EpochView final {
    EpochRequest request{};
    EpochPhase phase{EpochPhase::none};
    std::uint64_t begin_sequence{}, commit_sequence{};
};
} // namespace research
