#pragma once
#include "research/strategy.hpp"
#include <ostream>
namespace research {
inline constexpr std::uint32_t target_publication_schema = 1;
enum class TargetReason : std::uint8_t {
    unavailable,
    trade,
    ambiguity_band,
    cost_band,
    discrete_hold,
    boundary_hold,
    invalid_input,
    future_input,
    expired,
    infeasible,
    numeric_failure,
    drawdown_override,
    unsupported,
    scheduled_closeout_override
};
enum class TargetConstraint : std::uint32_t {
    lower = 1U,
    upper = 2U,
    configured = 4U,
    position = 8U,
    notional = 16U,
    liquidity = 32U,
    zero_curvature = 64U,
    drawdown = 128U,
    scheduled_closeout = 256U
};
struct TargetPolicyConfig final {
    TargetConfig target{};
    RiskConfig risk{};
    Quantity step{1};
    Money fee_per_asset{};
    bool market_cost_floor{true}; // false only for an explicit decision ablation
};
// A derived publication: not an order authorization. Bound flags describe
// candidate, before the separate safety overrides of the selected target.
struct TargetPublication final {
    std::uint64_t decision_id{}, model_version{};
    Stamp basis{};
    Time created{}, evaluated{}, valid_until{};
    Duration horizon{};
    Quantity current{}, candidate{}, target{}, lower{}, upper{}, step{};
    double objective{}, cost_per_asset{}, curvature{};
    std::uint32_t active_constraints{};
    Status status{Status::unavailable};
    TargetReason reason{TargetReason::unavailable};
    constexpr bool operator==(const TargetPublication&) const noexcept = default;
};
[[nodiscard]] TargetPublication publish_target(Quantity current, const Forecast&,
                                               const Observation&, Time now,
                                               const TargetPolicyConfig&) noexcept;
// Re-evaluate freshness without extending the original expiration.
[[nodiscard]] TargetPublication inspect_target(TargetPublication, Time now) noexcept;
void target_report(std::ostream&, const TargetPublication&);
static_assert(std::is_trivially_copyable_v<TargetPublication>);
} // namespace research
