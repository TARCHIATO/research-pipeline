#include "research/risk_runtime.hpp"
#include "research/simulation.hpp"
namespace research {
bool valid_risk_runtime(const PipelineConfig& c) noexcept {
    const auto& r = c.risk_control;
    if (!r.enabled)
        return r.source == 0 && r.budget == risk_budget::Budget{} &&
               r.pacing == risk_liquidation::Config{} &&
               r.history == RiskHistoryPolicy::session_retention;
    return r.history <= RiskHistoryPolicy::rolling_window &&
           risk_liquidation::valid(r.pacing, r.budget.liquidation_horizon) &&
           (!r.pacing.enabled || (r.pacing.burst.value <= r.budget.max_child.value &&
                                  r.pacing.burst.value <= c.tracking.max_child.value)) &&
           r.source != 0 && r.budget.identity == c.identity && c.capital.enabled &&
           c.cost_runtime.enabled && c.quantity_step.value == 1 &&
           c.tracking.mode == Mode::directional && c.epoch_source == 0 &&
           default_decision_policy(c.decision_policy) &&
           risk_budget::validate(r.budget) == Status::ok;
}
} // namespace research
