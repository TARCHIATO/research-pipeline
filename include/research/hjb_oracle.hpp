#pragma once
#include "research/contracts.hpp"
#include <span>
namespace research::hjb_oracle {
inline constexpr std::uint32_t schema = 1;
inline constexpr std::size_t knot_capacity = 65;
struct Number final {
    double high{}, low{};
    constexpr bool operator==(const Number&) const noexcept = default;
};
struct Knot final {
    double time{}, eta{1}, risk{}, drift{};
    constexpr bool operator==(const Knot&) const noexcept = default;
};
struct Request final {
    std::span<const Knot> knots{}; // Continuous piecewise affine, chronological, first time=0.
    double terminal{}, query{}, inventory{};
    double absolute_tolerance{1e-22}, relative_tolerance{1e-20};
    std::uint32_t rhs_budget{200000};
};
enum class Reason : std::uint8_t { complete, input, budget, step_underflow, numerical };
struct Solution final {
    Status status{Status::unavailable};
    Reason reason{Reason::input};
    Number a{}, b{}, c{}, value{}, gradient{}, unconstrained_sell_rate{};
    std::uint32_t rhs_evaluations{}, accepted_steps{}, rejected_steps{}, segments{};
    double maximum_accepted_error_ratio{}, last_error_ratio{};
    bool at_terminal{}, sell_only_instantaneous{};
};
// Offline reference, no grid interpolation, no order/account authorization.
// Budget bounds RHS calls; error estimates are local, not rigorous global bounds.
[[nodiscard]] Solution solve(const Request&) noexcept;
} // namespace research::hjb_oracle
