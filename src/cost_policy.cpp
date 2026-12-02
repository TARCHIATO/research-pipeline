#include "research/cost_policy.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
namespace research {
namespace {
bool nonnegative(double x) noexcept {
    return std::isfinite(x) && x >= 0;
}
bool quantity(Quantity q) noexcept {
    return q.value >= -max_policy_quantity && q.value <= max_policy_quantity;
}
bool valid(const ResolvedCosts& c) noexcept {
    return c.status == Status::ok && c.horizon.value != 0 &&
           (c.mandate == Mode::directional || c.mandate == Mode::parent_execution) &&
           nonnegative(c.buy_entry) && nonnegative(c.sell_entry) && nonnegative(c.readjustment) &&
           nonnegative(c.long_exit) && nonnegative(c.short_exit) && nonnegative(c.short_borrow) &&
           (c.mandate != Mode::parent_execution || (c.long_exit == 0 && c.short_exit == 0));
}
} // namespace
bool valid_cost_runtime(const CostRuntimeConfig& c, Mode mode, Duration horizon,
                        Money fee) noexcept {
    const auto& m = c.model;
    if (!c.enabled)
        return c.source == 0 && c.version == 0 && c.available.value == 0 &&
               c.valid_until.value == 0 && c.horizon.value == 0 && m.buy_entry_extra == 0 &&
               m.sell_entry_extra == 0 && m.buy_exit_extra == 0 && m.sell_exit_extra == 0 &&
               m.readjustment == 0 && m.short_borrow_per_asset_second == 0 &&
               m.fee_per_asset.value == 0;
    const bool mandate =
        (mode == Mode::directional && c.horizon.value != 0 && c.horizon == horizon) ||
        (mode == Mode::parent_execution && c.horizon.value == 0);
    return mandate && c.source != 0 && c.version != 0 && c.valid_until.value >= c.available.value &&
           m.fee_per_asset == fee && fee.value >= 0 && nonnegative(m.buy_entry_extra) &&
           nonnegative(m.sell_entry_extra) && nonnegative(m.buy_exit_extra) &&
           nonnegative(m.sell_exit_extra) && nonnegative(m.readjustment) &&
           nonnegative(m.short_borrow_per_asset_second);
}
Status cost_runtime_status(const CostRuntimeConfig& c, Time now) noexcept {
    if (!c.enabled)
        return Status::unsupported;
    if (now.value < c.available.value)
        return Status::future;
    return now.value > c.valid_until.value ? Status::stale : Status::ok;
}
ResolvedCosts resolve_costs(const Observation& o, Duration horizon, double floor,
                            const CostModel& model, Mode mode) noexcept {
    ResolvedCosts c{};
    c.horizon = horizon;
    c.mandate = mode;
    if (horizon.value == 0 || (mode != Mode::directional && mode != Mode::parent_execution) ||
        o.bid.value <= 0 || o.ask.value < o.bid.value || o.bid_size.value < 0 ||
        o.ask_size.value < 0 || model.fee_per_asset.value < 0 || !nonnegative(floor))
        return c;
    for (auto x :
         std::array{model.buy_entry_extra, model.sell_entry_extra, model.buy_exit_extra,
                    model.sell_exit_extra, model.readjustment, model.short_borrow_per_asset_second})
        if (!nonnegative(x))
            return c;
    const double touch =
        static_cast<double>(o.ask.value - o.bid.value) / (2.0 * static_cast<double>(money_scale)) +
        static_cast<double>(model.fee_per_asset.value) / static_cast<double>(money_scale);
    const double entry = std::max(floor, touch);
    c.buy_entry = entry + model.buy_entry_extra;
    c.sell_entry = entry + model.sell_entry_extra;
    c.readjustment = model.readjustment;
    if (mode == Mode::directional) {
        c.long_exit = touch + model.sell_exit_extra;
        c.short_exit = touch + model.buy_exit_extra;
    }
    c.short_borrow = model.short_borrow_per_asset_second * seconds(horizon);
    c.status = Status::ok;
    if (!valid(c))
        c.status = Status::overflow;
    return c;
}
CostProjection project_costs(Quantity current, Quantity terminal, const ResolvedCosts& c) noexcept {
    CostProjection p{};
    if (!quantity(current) || !quantity(terminal) || !valid(c))
        return p;
    const double delta = static_cast<double>(terminal.value - current.value);
    const double buy = std::max(0.0, delta), sell = std::max(0.0, -delta);
    const double long_q = static_cast<double>(std::max<std::int64_t>(0, terminal.value));
    const double short_q = static_cast<double>(std::max<std::int64_t>(0, -terminal.value));
    p.entry = c.buy_entry * buy + c.sell_entry * sell;
    p.readjustment = c.readjustment * std::abs(delta);
    p.exit = c.long_exit * long_q + c.short_exit * short_q;
    p.borrow = c.short_borrow * short_q;
    p.total = p.entry + p.readjustment + p.exit + p.borrow;
    p.status = nonnegative(p.total) ? Status::ok : Status::overflow;
    return p;
}
double cost_objective(Quantity q, Quantity current, const Forecast& f, double gamma,
                      const ResolvedCosts& c) noexcept {
    const auto p = project_costs(current, q, c);
    if (p.status != Status::ok || !nonnegative(gamma) || !nonnegative(f.variance) ||
        !nonnegative(f.ambiguity) || !std::isfinite(f.mean_change))
        return std::numeric_limits<double>::quiet_NaN();
    const double x = static_cast<double>(q.value);
    return x * f.mean_change - f.ambiguity * std::abs(x) - .5 * gamma * f.variance * x * x -
           p.total;
}
CommitmentAction commitment_action(Quantity target, const Account& a, Quantity bound,
                                   const Permission& permission, const TrackingConfig& tracking,
                                   Quantity step) noexcept {
    CommitmentAction out{};
    if (tracking.mode != Mode::directional) {
        out.status = Status::unsupported;
        out.reason = CommitmentReason::unsupported;
        return out;
    }
    if (!quantity(target) || !quantity(a.position) || bound.value < 0 ||
        bound.value > max_policy_quantity || a.pending_buy.value < 0 ||
        a.pending_buy.value > max_policy_quantity || a.pending_sell.value < 0 ||
        a.pending_sell.value > max_policy_quantity || step.value <= 0 ||
        step.value > max_policy_quantity || tracking.max_child.value <= 0 ||
        tracking.max_child.value > max_policy_quantity ||
        tracking.max_child.value % step.value != 0 || target.value < -bound.value ||
        target.value > bound.value)
        return out;
    out.desired = {target.value - a.position.value};
    const bool buy = out.desired.value > 0;
    out.pending_same = buy ? a.pending_buy : a.pending_sell;
    out.pending_opposite = buy ? a.pending_sell : a.pending_buy;
    const auto magnitude = std::abs(out.desired.value);
    if (magnitude == 0) {
        out.cancel_buys = a.pending_buy.value != 0;
        out.cancel_sells = a.pending_sell.value != 0;
        out.status = Status::ok;
        out.reason = out.cancel_buys || out.cancel_sells ? CommitmentReason::excess_pending
                                                         : CommitmentReason::at_target;
        return out;
    }
    if (out.pending_opposite.value != 0) {
        out.cancel_buys = !buy || out.pending_same.value > magnitude;
        out.cancel_sells = buy || out.pending_same.value > magnitude;
        out.status = Status::ok;
        out.reason = CommitmentReason::opposite_pending;
        return out;
    }
    if (out.pending_same.value > magnitude) {
        out.cancel_buys = buy;
        out.cancel_sells = !buy;
        out.status = Status::ok;
        out.reason = CommitmentReason::excess_pending;
        return out;
    }
    if (out.pending_same.value == magnitude) {
        out.status = Status::ok;
        out.reason = CommitmentReason::already_covered;
        return out;
    }
    const auto delta = tracking_delta(target, a, bound, permission, tracking, step);
    out.status = delta.status;
    if (!delta) {
        out.reason = delta.status == Status::unavailable ? CommitmentReason::permission
                                                         : CommitmentReason::invalid;
        return out;
    }
    out.delta = delta.value;
    out.reason = delta.value.value == 0 ? CommitmentReason::constrained : CommitmentReason::none;
    return out;
}
bool default_decision_policy(const DecisionPolicy& s) noexcept {
    return s == DecisionPolicy{};
}
bool valid_decision_policy(const DecisionPolicy& s, Quantity step) noexcept {
    return s.variant <= DecisionVariant::without_prudence && s.exposure_eighths >= 1 &&
           s.exposure_eighths <= 8 && step.value > 0 &&
           (s.variant == DecisionVariant::fixed_sign
                ? s.fixed_sign_size.value > 0 && s.fixed_sign_size.value <= max_policy_quantity &&
                      s.fixed_sign_size.value % step.value == 0
                : s.fixed_sign_size.value == 0);
}
CostDecision cost_decision(const Account& a, const Forecast& f, const Observation& o, Time now,
                           const Permission& permission, const CostPolicyConfig& c) noexcept {
    CostDecision out{};
    if (c.tracking.mode != Mode::directional) {
        out.status = Status::unsupported;
        return out;
    }
    if (!valid_decision_policy(c.selection, c.step) || !std::isfinite(f.mean_change) ||
        !nonnegative(f.ambiguity) || !nonnegative(f.variance) ||
        !nonnegative(c.target.risk_aversion))
        return out;
    out.costs = resolve_costs(o, f.horizon, c.target.cost_per_asset, c.costs, c.tracking.mode);
    if (out.costs.status != Status::ok) {
        out.status = out.costs.status;
        return out;
    }
    if (!quantity(a.position) || a.pending_buy.value < 0 ||
        a.pending_buy.value > max_policy_quantity || a.pending_sell.value < 0 ||
        a.pending_sell.value > max_policy_quantity)
        return out;
    auto effective_forecast = f;
    if (c.selection.variant == DecisionVariant::without_prudence)
        effective_forecast.ambiguity = 0;
    auto k = out.costs;
    if (c.selection.variant == DecisionVariant::without_costs)
        k.buy_entry = k.sell_entry = k.readjustment = k.long_exit = k.short_exit = k.short_borrow =
            0;
    // Exact reduction to the symmetric oracle, with constant .5*(buy-sell)*q0.
    const double buy = k.buy_entry + k.readjustment, sell = k.sell_entry + k.readjustment;
    const double short_carry = k.short_exit + k.short_borrow;
    out.average_change_cost = .5 * buy + .5 * sell;
    out.adjusted_mean =
        f.mean_change - (.5 * buy - .5 * sell) - (.5 * k.long_exit - .5 * short_carry);
    out.adjusted_ambiguity = effective_forecast.ambiguity + .5 * k.long_exit + .5 * short_carry;
    if (!nonnegative(buy) || !nonnegative(sell) || !nonnegative(short_carry) ||
        !nonnegative(out.average_change_cost) || !nonnegative(out.adjusted_ambiguity) ||
        !std::isfinite(out.adjusted_mean)) {
        out.status = Status::overflow;
        return out;
    }
    auto transformed = f;
    transformed.mean_change = out.adjusted_mean;
    transformed.ambiguity = out.adjusted_ambiguity;
    auto cfg = c.target;
    cfg.cost_per_asset = out.average_change_cost;
    out.policy = publish_target(a.position, transformed, o, now, {cfg, c.risk, c.step, {0}, false});
    out.status = out.policy.status;
    if (out.status != Status::ok)
        return out;
    if (c.selection.variant == DecisionVariant::fixed_sign || c.selection.exposure_eighths != 8) {
        auto desired = out.policy.target.value;
        if (c.selection.variant == DecisionVariant::fixed_sign)
            desired = f.mean_change == 0  ? 0
                      : f.mean_change > 0 ? c.selection.fixed_sign_size.value
                                          : -c.selection.fixed_sign_size.value;
        std::int64_t scaled{};
        if (!checked_mul(desired, c.selection.exposure_eighths, scaled)) {
            out.status = out.policy.status = Status::overflow;
            return out;
        }
        const auto relative = scaled - 8 * a.position.value;
        const auto base = a.position.value + (relative / (8 * c.step.value)) * c.step.value;
        auto selected = std::clamp(base, out.policy.lower.value, out.policy.upper.value);
        const auto other = std::clamp(base + (relative < 0 ? -c.step.value : c.step.value),
                                      out.policy.lower.value, out.policy.upper.value);
        const auto distance = [&](std::int64_t q) { return std::abs(8 * q - scaled); };
        if (distance(other) < distance(selected) ||
            (distance(other) == distance(selected) &&
             (std::abs(other - a.position.value) < std::abs(selected - a.position.value) ||
              (std::abs(other - a.position.value) == std::abs(selected - a.position.value) &&
               std::abs(other) < std::abs(selected)))))
            selected = other;
        out.policy.target = out.policy.candidate = {selected};
        auto& p = out.policy;
        p.active_constraints &= static_cast<std::uint32_t>(TargetConstraint::zero_curvature);
        const auto cap = std::min(c.target.limit.value, position_limit(o, c.risk).value.value);
        const auto flag = [&](TargetConstraint t) {
            p.active_constraints |= static_cast<std::uint32_t>(t);
        };
        if (p.target == p.lower)
            flag(TargetConstraint::lower);
        if (p.target == p.upper)
            flag(TargetConstraint::upper);
        if (p.target == p.lower || p.target == p.upper) {
            if (cap == c.target.limit.value)
                flag(TargetConstraint::configured);
            if (cap == c.risk.max_position.value)
                flag(TargetConstraint::position);
            if (cap == c.risk.max_notional.value / o.ask.value)
                flag(TargetConstraint::notional);
            const auto liquid = static_cast<std::int64_t>(std::min(
                std::floor(c.risk.max_top_participation *
                           static_cast<double>(std::min(o.bid_size.value, o.ask_size.value))),
                static_cast<double>(max_policy_quantity)));
            if (cap == liquid)
                flag(TargetConstraint::liquidity);
        }
        p.reason = p.target == a.position ? TargetReason::discrete_hold : TargetReason::trade;
    }
    out.policy.objective = cost_objective(out.policy.target, a.position, effective_forecast,
                                          c.target.risk_aversion, k);
    if (!std::isfinite(out.policy.objective)) {
        out.status = out.policy.status = Status::overflow;
        return out;
    }
    out.projected = project_costs(a.position, out.policy.target, out.costs);
    if (out.projected.status != Status::ok) {
        out.status = out.policy.status = out.projected.status;
        return out;
    }
    const auto bound = position_limit(o, c.risk);
    out.action =
        commitment_action(out.policy.target, a, bound.value, permission, c.tracking, c.step);
    if (out.action.status != Status::ok)
        out.status = out.action.status;
    return out;
}
} // namespace research
