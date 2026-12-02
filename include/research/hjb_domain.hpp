#pragma once
#include "research/informed_hjb.hpp"
namespace research::hjb_domain {
inline constexpr std::uint32_t schema = 1;
enum class Direction : std::uint8_t { hold, sell, buy, uncertain };
enum Incident : std::uint32_t {
    deadline = 1U,
    short_inventory = 2U,
    buying = 4U,
    sale_from_flat = 8U,
    rate_capacity = 16U,
    uncertain_sign = 32U,
    terminal_residual = 64U,
    horizon_capacity = 128U,
    slower_sale = 256U,
    faster_sale = 512U
};
struct Point final {
    Status model_status{Status::unavailable};
    double time{}, horizon{}, inventory{}, eta{1}, a{}, b{}, maximum_rate{1e6}, rate_uncertainty{};
};
struct Assessment final {
    Status status{Status::unavailable};
    Direction direction{Direction::uncertain};
    double rate{}, zero_drift_rate{}, rate_lower{}, rate_upper{}, required_average{},
        remaining_capacity{};
    std::uint32_t incidents{};
    bool sell_only_compatible{}, completion_possible_under_constant_capacity{};
};
struct Boundary final {
    Status status{Status::unavailable};
    double critical_drift{}, rate_sensitivity{}, a{};
    bool defined{}, within_drift_domain{};
};
[[nodiscard]] Assessment assess(const Point&) noexcept;
[[nodiscard]] Boundary constant_buy_boundary(informed_hjb::Parameters, double remaining,
                                             double inventory) noexcept;
struct Scenario final {
    double eta{1}, terminal{}, drift{}, inventory{}, horizon{1};
};
enum class Mandate : std::uint8_t { soft_terminal, hard_completion, projected_zero_terminal };
struct Policy final {
    Status status{Status::unavailable};
    Mandate mandate{Mandate::soft_terminal};
    Scenario scenario{};
    double start{}, duration{}, end{}, initial_rate{}, acceleration{}, remaining{}, peak_rate{};
    double exposure{}, impact{}, drift_cost{}, terminal_cost{}, objective{}, mass_residual{};
    bool completed{}, optimal_for_declared_problem{};
};
struct PathPoint final {
    Status status{Status::unavailable};
    double inventory{}, rate{}, running_cost{};
    bool at_terminal{};
};
// Analytic references with r=0, constant coefficients, sell-only inventory>=0,
// no participation/rate cap. They are research policies, never account facts.
[[nodiscard]] Policy sell_only_reference(const Scenario&,
                                         Mandate = Mandate::soft_terminal) noexcept;
// Special comparison: clip the unconstrained r=kappa=0 rate, then stop at flat.
// This is not certified as a constrained optimum.
[[nodiscard]] Policy projected_zero_terminal(const Scenario&) noexcept;
[[nodiscard]] PathPoint sample(const Policy&, double physical_time) noexcept;
} // namespace research::hjb_domain
