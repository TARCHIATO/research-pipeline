#pragma once
#include "research/contracts.hpp"
namespace research::informed_hjb {
inline constexpr std::uint32_t schema = 1;
// Monetary objective: integral[eta*v² + risk*q²/2 - drift*q]dt
//                    + terminal*q(T)²/2, dq/dt=-v (v>0 sells).
// Coefficients are constant over the declared horizon; no Forecast calibration.
struct Parameters final {
    double eta{1}, risk{}, terminal{}, drift{};
    constexpr bool operator==(const Parameters&) const noexcept = default;
};
struct Coefficients final {
    Status status{Status::unavailable};
    double a{}, b{}, c{}; // V(t,q)=a*q²/2+b*q+c, in monetary units.
};
struct Evaluation final {
    Status status{Status::unavailable};
    Coefficients coefficients{};
    double value{}, inventory_gradient{}, unconstrained_sell_rate{};
    bool at_terminal{}, sell_only_instantaneous{};
};
// Qualified scalar domain: eta in [1e-12,1e12], risk/terminal in [0,1e12],
// |drift|<=1e12, remaining seconds in [0,1e6], |inventory|<=1e9.
// No journal, reservation, order, grid interpolation or trading authorization.
[[nodiscard]] Status validate(const Parameters&, double remaining_seconds) noexcept;
[[nodiscard]] Coefficients solve(const Parameters&, double remaining_seconds) noexcept;
[[nodiscard]] Evaluation evaluate(const Parameters&, double remaining_seconds,
                                  double inventory) noexcept;
} // namespace research::informed_hjb
