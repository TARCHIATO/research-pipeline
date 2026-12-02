#include "research/risk_shock.hpp"
#include <algorithm>
#include <cstdlib>
namespace research::risk_shock {
Result<Calibration> calibrate(Quantity q, Price sigma, Price mid) noexcept {
    if (q.value <= 0 || q.value > max_policy_quantity || sigma.value <= 0 || mid.value <= 0)
        return {{}, Status::invalid};
    std::int64_t risk{};
    if (!checked_mul(q.value, sigma.value, risk))
        return {{}, Status::overflow};
    return {{q, sigma, mid, {risk}}, Status::ok};
}
Candidate candidate(const Calibration& c, Policy policy, int sign,
                    const risk_execution::Config& config, const Account& account,
                    const Observation& quote, const risk_budget::Inputs& inputs,
                    Time now) noexcept {
    Candidate out{};
    out.policy = policy;
    const auto known = calibrate(c.reference, c.sigma, c.reference_mid);
    if (!known || known.value.monetary_risk != c.monetary_risk ||
        c.monetary_risk != config.budget.risk_money || (sign != -1 && sign != 1) ||
        policy > Policy::liquidity_aware) {
        out.status = Status::invalid;
        return out;
    }
    const auto view = risk_execution::inspect(config, account, quote, inputs, now);
    out.status = view.status;
    if (view.status != Status::ok)
        return out;
    const auto vol =
        std::min(config.budget.max_position.value, c.monetary_risk.value / inputs.sigma_h.value);
    const auto bound = sign > 0 ? view.upper.value : -view.lower.value;
    const auto magnitude = policy == Policy::constant_size              ? c.reference.value
                           : policy == Policy::constant_volatility_risk ? vol
                                                                        : std::min(vol, bound);
    out.requested = {sign * magnitude};
    Permission permission{};
    permission.may_increase = permission.may_reduce = true;
    const auto plan =
        risk_execution::track(config, account, out.requested, quote, inputs, now, permission);
    out.status = plan.status;
    out.reason = plan.reason;
    if (plan.status != Status::ok)
        return out;
    out.guarded_target = plan.target;
    out.suggested = plan.suggested;
    out.clipped = plan.target != out.requested;
    if (!checked_mul(magnitude, inputs.sigma_h.value, out.requested_risk.value) ||
        !checked_mul(std::abs(plan.target.value), inputs.sigma_h.value, out.guarded_risk.value))
        out.status = Status::overflow;
    return out;
}
namespace {
bool marked(const Account& a, Price mid, Money& out) noexcept {
    std::int64_t value{};
    return checked_mul(a.position.value, mid.value, value) &&
           checked_add(a.cash.value, value, out.value);
}
Liquidation liquidate(const liquidation_schedule::Input& in, const Ledger<>& ledger, Money mark,
                      liquidation_schedule::Workspace& work) noexcept {
    Liquidation out{};
    const auto view =
        risk_execution::inspect(in.risk, ledger.account(), in.observation, in.inputs, in.now);
    out.capacity = view.risk.liquidation_capacity;
    const auto p = liquidation_schedule::project(in, ledger, {}, work);
    out.status = p.status;
    out.reason = p.reason;
    const auto& s = p.scenarios[0]; // no live commitments in the comparison domain
    out.remaining = s.remaining;
    out.children = s.children;
    out.final_cash = s.final_cash;
    out.final_fees = s.final_fees;
    if (p.status == Status::ok && p.completed == 4) {
        out.duration = {s.completion.value - in.now.value};
        if (!checked_sub(mark.value, s.final_cash.value, out.exit_cost.value)) {
            out.status = Status::overflow;
            return out;
        }
        out.cost_defined = true;
    }
    return out;
}
} // namespace
Comparison compare(const Calibration& c, const liquidation_schedule::Input& in,
                   const Ledger<>& ledger, Quantity execution_volume,
                   liquidation_schedule::Workspace& work) noexcept {
    Comparison out{};
    const auto known = calibrate(c.reference, c.sigma, c.reference_mid);
    const auto& a = ledger.account();
    if (!known || known.value.monetary_risk != c.monetary_risk ||
        c.monetary_risk != in.risk.budget.risk_money || execution_volume.value < 0 ||
        (a.position.value != c.reference.value && a.position.value != -c.reference.value) ||
        a.pending_buy.value || a.pending_sell.value || &ledger == &work.modeled)
        return out;
    if (in.status != Status::ok) {
        out.status = in.status;
        return out;
    }
    const auto view = risk_execution::inspect(in.risk, a, in.observation, in.inputs, in.now);
    out.status = view.status;
    if (view.status != Status::ok)
        return out;
    out.assessment = view.risk;
    out.initial_risk = c.monetary_risk;
    // Explicit floor-mid convention; fixtures use even spreads.
    const Price mid{in.observation.bid.value +
                    (in.observation.ask.value - in.observation.bid.value) / 2};
    if (!marked(a, c.reference_mid, out.before_mark) || !marked(a, mid, out.shock_mark) ||
        !checked_sub(out.before_mark.value, out.shock_mark.value, out.gap_loss.value)) {
        out.status = Status::overflow;
        return out;
    }
    const auto sign = a.position.value > 0 ? 1 : -1;
    for (unsigned i = 0; i < out.candidates.size(); ++i) {
        out.candidates[i] = candidate(c, static_cast<Policy>(i), sign, in.risk, a, in.observation,
                                      in.inputs, in.now);
        if (out.candidates[i].status != Status::ok) {
            out.status = out.candidates[i].status;
            return out;
        }
    }
    out.same_guarded_target =
        out.candidates[0].guarded_target == out.candidates[1].guarded_target &&
        out.candidates[0].guarded_target == out.candidates[2].guarded_target;
    out.announced = liquidate(in, ledger, out.shock_mark, work);
    auto actual = in;
    actual.inputs.market_volume = execution_volume;
    const auto actual_view =
        risk_execution::inspect(actual.risk, a, actual.observation, actual.inputs, actual.now);
    if (actual_view.status != Status::ok) {
        out.status = actual_view.status;
        return out;
    }
    if (actual.pacing) {
        const auto s = actual.pacer.publish(actual_view.risk.liquidation_capacity,
                                            actual.valid_until, actual.now);
        if (s != Status::ok) {
            out.status = s;
            return out;
        }
    }
    out.execution_scenario = liquidate(actual, ledger, out.shock_mark, work);
    out.status = Status::ok; // projections retain their own blocked/expired status
    return out;
}
} // namespace research::risk_shock
