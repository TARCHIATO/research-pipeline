#include "research/strategy.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
namespace research {
Result<Forecast> forecast_imbalance(const Observation& o, Time now,
                                    const ForecastConfig& c) noexcept {
    if (o.stamp.quality != Quality::valid || o.bid.value <= 0 || o.ask.value < o.bid.value ||
        o.bid_size.value < 0 || o.ask_size.value < 0 || !std::isfinite(c.imbalance_coefficient) ||
        !std::isfinite(c.variance) || c.variance < 0.0 || !std::isfinite(c.ambiguity) ||
        c.ambiguity < 0.0 || c.horizon.value == 0 || c.ttl.value == 0 ||
        o.stamp.available.value > now.value)
        return {};
    const auto until = advance(now, c.ttl);
    if (!until)
        return {{}, until.status};
    // Cast before addition: a valid pair of large quantities can overflow int64.
    const double total =
        static_cast<double>(o.bid_size.value) + static_cast<double>(o.ask_size.value);
    if (total <= 0.0)
        return {{}, Status::unavailable};
    const double imbalance =
        (static_cast<double>(o.bid_size.value) - static_cast<double>(o.ask_size.value)) / total;
    return {{o.stamp, now, until.value, c.horizon, c.imbalance_coefficient * imbalance, c.variance,
             c.ambiguity, 1},
            Status::ok};
}
double target_objective(Quantity q, Quantity current, const Forecast& f,
                        const TargetConfig& c) noexcept {
    const double x = static_cast<double>(q.value), q0 = static_cast<double>(current.value);
    return x * f.mean_change - f.ambiguity * std::abs(x) - c.cost_per_asset * std::abs(x - q0) -
           0.5 * c.risk_aversion * f.variance * x * x;
}
Result<Quantity> robust_target(Quantity current, const Forecast& f, const TargetConfig& c,
                               Quantity step) noexcept {
    if (step.value <= 0 || step.value > max_policy_quantity || c.limit.value < 0 ||
        c.limit.value > max_policy_quantity || current.value < -max_policy_quantity ||
        current.value > max_policy_quantity || !std::isfinite(c.cost_per_asset) ||
        c.cost_per_asset < 0.0 || !std::isfinite(c.risk_aversion) || c.risk_aversion < 0.0 ||
        !std::isfinite(f.mean_change) || !std::isfinite(f.ambiguity) || f.ambiguity < 0.0 ||
        !std::isfinite(f.variance) || f.variance < 0.0)
        return {};
    const double curvature = c.risk_aversion * f.variance;
    if (!std::isfinite(curvature))
        return {{}, Status::overflow};
    const auto cap = c.limit.value;
    const double domain = static_cast<double>(cap),
                 turnover_domain = domain + std::abs(static_cast<double>(current.value));
    if (!std::isfinite(domain * std::abs(f.mean_change)) || !std::isfinite(domain * f.ambiguity) ||
        !std::isfinite(turnover_domain * c.cost_per_asset) ||
        !std::isfinite(curvature * domain * domain))
        return {{}, Status::overflow};
    const auto floor_div = [](std::int64_t n, std::int64_t d) noexcept {
        const auto q = n / d;
        return q - (n % d < 0 ? 1 : 0);
    };
    const auto anchor = ((current.value % step.value) + step.value) % step.value;
    const auto low = anchor - floor_div(cap + anchor, step.value) * step.value;
    const auto high = anchor + floor_div(cap - anchor, step.value) * step.value;
    if (low > high)
        return {{}, Status::infeasible};
    Quantity best{low};
    double score = target_objective(best, current, f, c);
    if (!std::isfinite(score))
        return {{}, Status::overflow};
    const auto evaluate = [&](std::int64_t n) noexcept {
        if (n < low || n > high)
            return;
        const Quantity q{n};
        const auto value = target_objective(q, current, f, c);
        const auto turnover = std::abs(q.value - current.value),
                   old_turnover = std::abs(best.value - current.value);
        if (value > score || (value == score && (turnover < old_turnover ||
                                                 (turnover == old_turnover &&
                                                  std::abs(q.value) < std::abs(best.value))))) {
            best = q;
            score = value;
        }
    };
    const auto consider = [&](std::int64_t n) noexcept {
        n = std::clamp(n, -cap, cap);
        const auto lower = anchor + floor_div(n - anchor, step.value) * step.value;
        evaluate(lower);
        if (step.value > 1)
            evaluate(lower + step.value);
    };
    consider(current.value);
    consider(-cap);
    consider(cap);
    consider(0);
    consider(current.value);
    if (curvature > 0.0) {
        // On each smooth region the stationary point has this form. Evaluating
        // all candidates plus kinks solves the concave integer problem exactly.
        for (const double sign_q : std::array{-1.0, 1.0})
            for (const double sign_trade : std::array{-1.0, 1.0}) {
                const double numerator =
                    f.mean_change - f.ambiguity * sign_q - c.cost_per_asset * sign_trade;
                if (!std::isfinite(numerator))
                    return {{}, Status::overflow};
                const double x = std::clamp(numerator / curvature, -static_cast<double>(cap),
                                            static_cast<double>(cap));
                consider(static_cast<std::int64_t>(std::floor(x)));
                consider(static_cast<std::int64_t>(std::ceil(x)));
            }
    }
    if (!std::isfinite(score))
        return {{}, Status::overflow};
    return {best, Status::ok};
}
Result<Quantity> position_limit(const Observation& o, const RiskConfig& c) noexcept {
    if (o.bid.value <= 0 || o.ask.value < o.bid.value || o.bid_size.value < 0 ||
        o.ask_size.value < 0 || c.max_position.value < 0 ||
        c.max_position.value > max_policy_quantity || c.max_notional.value < 0 ||
        !std::isfinite(c.max_top_participation) || c.max_top_participation < 0.0 ||
        c.max_top_participation > 1.0)
        return {};
    const auto notional_bound = c.max_notional.value / o.ask.value;
    const double liquid =
        std::floor(c.max_top_participation *
                   static_cast<double>(std::min(o.bid_size.value, o.ask_size.value)));
    const auto liquidity_bound =
        static_cast<std::int64_t>(std::min(liquid, static_cast<double>(max_policy_quantity)));
    return {{std::min({c.max_position.value, notional_bound, liquidity_bound})}, Status::ok};
}
bool admissible_order(const Account& a, Side side, Quantity q, Quantity bound,
                      bool reduce_only) noexcept {
    if (q.value <= 0 || q.value > max_policy_quantity || bound.value < 0 ||
        bound.value > max_policy_quantity || a.position.value < -max_policy_quantity ||
        a.position.value > max_policy_quantity || a.pending_buy.value > max_policy_quantity ||
        a.pending_sell.value > max_policy_quantity || (side != Side::buy && side != Side::sell) ||
        a.pending_buy.value < 0 || a.pending_sell.value < 0)
        return false;
    std::int64_t high{}, low{}, next{};
    if (!checked_add(a.position.value, a.pending_buy.value, high) ||
        !checked_sub(a.position.value, a.pending_sell.value, low))
        return false;
    if (reduce_only || high > bound.value || low < -bound.value) {
        // Do not permit a possible fill to cross flat, even if opposite orders
        // later fail to execute. Never net buy and sell commitments.
        if (side == Side::buy)
            return high < 0 && q.value <= -high;
        return low > 0 && q.value <= low;
    }
    if (side == Side::buy)
        return checked_add(high, q.value, next) && next <= bound.value;
    return checked_sub(low, q.value, next) && next >= -bound.value;
}
Result<Quantity> tracking_delta(Quantity target, const Account& a, Quantity bound,
                                const Permission& p, const TrackingConfig& c,
                                Quantity step) noexcept {
    if (step.value <= 0 || step.value > max_policy_quantity || c.mode != Mode::directional ||
        c.max_child.value <= 0 || c.max_child.value > max_policy_quantity || bound.value < 0 ||
        bound.value > max_policy_quantity || a.position.value < -max_policy_quantity ||
        a.position.value > max_policy_quantity || target.value < -bound.value ||
        target.value > bound.value)
        return {};
    if (!p.may_reduce && !p.may_increase)
        return {{}, Status::unavailable};
    std::int64_t desired{};
    if (!checked_sub(target.value, a.position.value, desired))
        return {{}, Status::overflow};
    const auto pending = desired >= 0 ? a.pending_buy.value : a.pending_sell.value;
    if (pending < 0)
        return {};
    const auto magnitude =
        std::min(c.max_child.value, std::max<std::int64_t>(0, std::abs(desired) - pending));
    if (magnitude == 0)
        return {{0}, Status::ok};
    const auto side = desired > 0 ? Side::buy : Side::sell;
    // Find largest admissible child in a monotone interval, bounded to 30 steps.
    std::int64_t lo = 0, hi = magnitude / step.value;
    while (lo < hi) {
        const auto mid = lo + (hi - lo + 1) / 2;
        if (admissible_order(a, side, {mid * step.value}, bound, !p.may_increase))
            lo = mid;
        else
            hi = mid - 1;
    }
    return {{(side == Side::buy ? lo : -lo) * step.value}, Status::ok};
}
Result<Quantity> parent_delta(const ParentOrder& parent, const Account& a, Quantity bound,
                              const Permission& p, Quantity max_child, Time now) noexcept {
    if (parent.remaining.value < 0 || parent.remaining.value > max_policy_quantity ||
        max_child.value <= 0 || max_child.value > max_policy_quantity || a.pending_buy.value < 0 ||
        a.pending_buy.value > max_policy_quantity || a.pending_sell.value < 0 ||
        a.pending_sell.value > max_policy_quantity ||
        (parent.side != Side::buy && parent.side != Side::sell))
        return {};
    if (parent.remaining.value == 0)
        return {{0}, Status::ok};
    if (now.value >= parent.deadline.value)
        return {{}, Status::infeasible};
    if (!p.may_reduce && !p.may_increase)
        return {{}, Status::unavailable};
    const auto pending = parent.side == Side::buy ? a.pending_buy.value : a.pending_sell.value;
    const auto n =
        std::min(max_child.value, std::max<std::int64_t>(0, parent.remaining.value - pending));
    if (n == 0)
        return {{0}, Status::ok};
    if (!admissible_order(a, parent.side, {n}, bound, !p.may_increase))
        return {{}, Status::infeasible};
    return {{parent.side == Side::buy ? n : -n}, Status::ok};
}
} // namespace research
