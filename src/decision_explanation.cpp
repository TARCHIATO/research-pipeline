#include "research/decision_explanation.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
namespace research::decision_explanation {
Terms decompose(Quantity q, Quantity current, const Forecast& f, double gamma,
                const ResolvedCosts& c) noexcept {
    Terms t{};
    const auto p = project_costs(current, q, c);
    if (p.status != Status::ok) {
        t.objective = std::numeric_limits<double>::quiet_NaN();
        return t;
    }
    const auto x = static_cast<double>(q.value);
    t.gain = x * f.mean_change;
    t.ambiguity = f.ambiguity * std::abs(x);
    t.risk = .5 * gamma * f.variance * x * x;
    t.entry = p.entry;
    t.readjustment = p.readjustment;
    t.exit = p.exit;
    t.borrow = p.borrow;
    t.objective = t.gain - t.ambiguity - t.risk - p.total;
    return t;
}
Explanation explain(const native_actor::IntentSnapshot& s, double gamma) noexcept {
    Explanation e{};
    if (!s.valid || !s.forecast_known || s.policy.status != Status::ok ||
        s.cost.status != Status::ok || s.risk_status != Status::ok)
        return e;
    e.status = Status::invalid;
    const auto& p = s.policy;
    const auto& f = s.forecast;
    const auto& c = s.cost.costs;
    const auto current = s.cost.policy.current;
    const auto h = p.step.value;
    if (!std::isfinite(gamma) || gamma < 0 || !std::isfinite(f.mean_change) ||
        !std::isfinite(f.ambiguity) || f.ambiguity < 0 || !std::isfinite(f.variance) ||
        f.variance < 0 || h <= 0 || h > 64 || p.lower.value > p.upper.value ||
        p.lower.value < -64 || p.upper.value > 64 || current.value < -64 || current.value > 64 ||
        (p.lower.value - current.value) % h || (p.upper.value - current.value) % h ||
        f.basis != p.basis || f.basis != s.observation.stamp || p.created.value > s.at.value ||
        f.available.value > s.at.value || f.valid_until.value < s.at.value ||
        c.horizon != f.horizon)
        return e;
    struct Opt {
        Quantity q{};
        double score{-std::numeric_limits<double>::infinity()};
    };
    std::array<Opt, 4> opt{};
    auto no_cost = c;
    no_cost.buy_entry = no_cost.sell_entry = no_cost.readjustment = no_cost.long_exit =
        no_cost.short_exit = no_cost.short_borrow = 0;
    auto no_ambiguity = f;
    no_ambiguity.ambiguity = 0;
    for (auto q = p.lower.value; q <= p.upper.value; q += h) {
        const std::array<double, 4> scores{
            decompose({q}, current, f, gamma, c).objective,
            decompose({q}, current, f, gamma, no_cost).objective,
            decompose({q}, current, f, 0, c).objective,
            decompose({q}, current, no_ambiguity, gamma, c).objective};
        for (std::size_t i = 0; i < 4; ++i) {
            const auto score = scores[i];
            if (!std::isfinite(score))
                return e;
            auto& best = opt[i];
            const auto delta = std::abs(q - current.value),
                       previous = std::abs(best.q.value - current.value);
            if (score > best.score ||
                (score == best.score &&
                 (delta < previous || (delta == previous && std::abs(q) < std::abs(best.q.value)))))
                best = {{q}, score};
        }
    }
    e.best = opt[0].q;
    e.best_objective = opt[0].score;
    e.best_without_costs = opt[1].q;
    e.best_without_risk = opt[2].q;
    e.best_without_ambiguity = opt[3].q;
    e.hold = decompose(current, current, f, gamma, c).objective;
    e.without_costs_gain = opt[1].score - decompose(current, current, f, gamma, no_cost).objective;
    e.without_risk_gain = opt[2].score - decompose(current, current, f, 0, c).objective;
    e.without_ambiguity_gain =
        opt[3].score - decompose(current, current, no_ambiguity, gamma, c).objective;
    e.selected = decompose(p.candidate, current, f, gamma, c);
    const auto close = [](double a, double b) {
        return std::isfinite(a) && std::isfinite(b) &&
               std::abs(a - b) <= 1e-14 + 1e-12 * std::max(std::abs(a), std::abs(b));
    };
    e.consistent = e.best == p.candidate && close(e.selected.objective, p.objective);
    e.economic_hold = p.candidate == current;
    e.already_reached = p.target == s.account.position;
    e.waiting_pending = !e.already_reached && s.venue_pending;
    e.execution_blocked =
        !e.already_reached && !e.waiting_pending &&
        (s.native_remaining.value == 0 || s.suggested.value == 0 || s.native_status != Status::ok ||
         (!s.permission.may_increase && !s.permission.may_reduce));
    e.costs_block = e.economic_hold && e.without_costs_gain > 1e-14;
    e.risk_blocks = e.economic_hold && e.without_risk_gain > 1e-14;
    e.ambiguity_blocks = e.economic_hold && e.without_ambiguity_gain > 1e-14;
    if (current.value == 0 && p.lower.value <= -h && p.upper.value >= h) {
        e.flat_thresholds = true;
        const auto step = static_cast<double>(h);
        const auto curvature = .5 * gamma * f.variance * step;
        e.long_threshold = f.ambiguity + c.buy_entry + c.readjustment + c.long_exit + curvature;
        e.short_threshold =
            f.ambiguity + c.sell_entry + c.readjustment + c.short_exit + c.short_borrow + curvature;
        e.plus_one = decompose({h}, current, f, gamma, c).objective;
        e.minus_one = decompose({-h}, current, f, gamma, c).objective;
    }
    e.status = Status::ok;
    return e;
}
} // namespace research::decision_explanation
