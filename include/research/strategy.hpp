#pragma once
#include "research/ledger.hpp"
#include "research/supervision.hpp"
namespace research {
struct ForecastConfig final {
    Duration horizon{1'000'000'000}, ttl{250'000'000};
    double imbalance_coefficient{0.002}; // currency/asset over horizon
    double variance{0.0004}, ambiguity{0.001};
};
[[nodiscard]] Result<Forecast> forecast_imbalance(const Observation&, Time,
                                                  const ForecastConfig&) noexcept;
struct TargetConfig final {
    double cost_per_asset{0.005}; // incremental one-way cost, currency/asset
    double risk_aversion{0.1};    // 1/currency
    Quantity limit{50};
};
[[nodiscard]] double target_objective(Quantity candidate, Quantity current, const Forecast&,
                                      const TargetConfig&) noexcept;
[[nodiscard]] Result<Quantity> robust_target(Quantity current, const Forecast&, const TargetConfig&,
                                             Quantity step = {1}) noexcept;
struct RiskConfig final {
    Quantity max_position{50};
    Money max_notional{10'000 * money_scale};
    double max_top_participation{0.1};
};
[[nodiscard]] Result<Quantity> position_limit(const Observation&, const RiskConfig&) noexcept;
[[nodiscard]] bool admissible_order(const Account&, Side, Quantity, Quantity bound,
                                    bool reduce_only = false) noexcept;
struct TrackingConfig final {
    Quantity max_child{10};
    Mode mode{Mode::directional};
};
struct ParentOrder final {
    Side side{Side::sell};
    Quantity remaining{};
    Time deadline{};
};
// First baseline only: bounded target tracking. This is not an MPC solver.
[[nodiscard]] Result<Quantity> tracking_delta(Quantity target, const Account&, Quantity bound,
                                              const Permission&, const TrackingConfig&,
                                              Quantity step = {1}) noexcept;
[[nodiscard]] Result<Quantity> parent_delta(const ParentOrder&, const Account&, Quantity bound,
                                            const Permission&, Quantity max_child,
                                            Time now) noexcept;
struct DrawdownBudget final {
    Money peak{}, limit{};
    bool breached{};
    [[nodiscard]] Status update(Money equity) noexcept {
        if (limit.value <= 0)
            return Status::invalid;
        if (equity.value > peak.value)
            peak = equity;
        std::int64_t loss{};
        if (!checked_sub(peak.value, equity.value, loss))
            return Status::overflow;
        if (loss >= limit.value)
            breached = true; // explicit latch, no automatic reset
        return Status::ok;
    }
};
} // namespace research
