#pragma once
#include "research/contracts.hpp"
namespace research {
struct NativeControlConfig final {
    bool required{};
    std::uint64_t source{};
    Duration ttl{};
    Duration minimum_interval{1};
};
struct NativeControl final {
    std::uint64_t id{}, source{};
    Identity identity{};
    std::uint64_t based_on_event{}, market_sequence{}, decision_id{};
    Time valid_until{};
    Quantity maximum_delta{};
    Status status{Status::unavailable};
    std::uint64_t parent_id{};
    constexpr bool operator==(const NativeControl&) const noexcept = default;
};
} // namespace research
