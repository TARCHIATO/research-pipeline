#pragma once
#include "research/liquidation_schedule.hpp"
namespace research::risk_shock {
// Public deterministic sensitivity, not a market backtest or a holdout.
struct Calibration final {
    Quantity reference{};
    Price sigma{}, reference_mid{};
    Money monetary_risk{};
};
[[nodiscard]] Result<Calibration> calibrate(Quantity, Price sigma, Price reference_mid) noexcept;
enum class Policy : std::uint8_t { constant_size, constant_volatility_risk, liquidity_aware };
struct Candidate final {
    Policy policy{};
    Status status{Status::unavailable};
    risk_execution::Reason reason{risk_execution::Reason::unavailable};
    Quantity requested{}, guarded_target{}, suggested{};
    Money requested_risk{}, guarded_risk{};
    bool clipped{};
};
// Fixed signal direction, updated account. Advisory before real quota/pacing.
[[nodiscard]] Candidate candidate(const Calibration&, Policy, int sign,
                                  const risk_execution::Config&, const Account&, const Observation&,
                                  const risk_budget::Inputs&, Time) noexcept;
struct Liquidation final {
    Status status{Status::unavailable};
    liquidation_schedule::Reason reason{liquidation_schedule::Reason::input};
    Duration duration{};
    Quantity capacity{}, remaining{};
    std::uint32_t children{};
    Money final_cash{}, final_fees{}, exit_cost{};
    bool cost_defined{};
};
struct Comparison final {
    Status status{Status::invalid};
    Money initial_risk{}, before_mark{}, shock_mark{}, gap_loss{};
    risk_budget::Assessment assessment{};
    std::array<Candidate, 3> candidates{};
    Liquidation announced{}, execution_scenario{};
    bool same_guarded_target{};
};
// Both projections liquidate the SAME untouched pre-response Ledger. Only the
// volume is overridden in the execution sensitivity. It never sizes a target.
// Requested/guarded targets are advisory: no instantaneous rebalancing assumed.
[[nodiscard]] Comparison compare(const Calibration&, const liquidation_schedule::Input&,
                                 const Ledger<>&, Quantity execution_volume,
                                 liquidation_schedule::Workspace&) noexcept;
} // namespace research::risk_shock
