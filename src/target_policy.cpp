#include "research/target_policy.hpp"
#include <algorithm>
#include <cmath>
namespace research {
namespace {
TargetReason failure(Status s) noexcept {
    switch (s) {
    case Status::future:
        return TargetReason::future_input;
    case Status::stale:
        return TargetReason::expired;
    case Status::infeasible:
        return TargetReason::infeasible;
    case Status::overflow:
        return TargetReason::numeric_failure;
    default:
        return TargetReason::invalid_input;
    }
}
} // namespace
TargetPublication publish_target(Quantity current, const Forecast& f, const Observation& o,
                                 Time now, const TargetPolicyConfig& c) noexcept {
    TargetPublication p{};
    p.basis = f.basis;
    p.created = p.evaluated = now;
    p.valid_until = f.valid_until;
    p.horizon = f.horizon;
    p.model_version = f.model_version;
    p.current = current;
    p.step = c.step;
    const auto fail = [&](Status s) {
        p.status = s;
        p.reason = failure(s);
        return p;
    };
    const auto fresh = validate_forecast(f, o, now);
    if (fresh != Status::ok)
        return fail(fresh);
    if (c.fee_per_asset.value < 0)
        return fail(Status::invalid);
    const auto limit = position_limit(o, c.risk);
    if (!limit)
        return fail(limit.status);
    // Validate the original configured limit as well as the effective one.
    if (c.target.limit.value < 0 || c.target.limit.value > max_policy_quantity)
        return fail(Status::invalid);
    auto cfg = c.target;
    const auto cap = std::min(cfg.limit.value, limit.value.value);
    cfg.limit = {cap};
    const double touch =
        static_cast<double>(o.ask.value - o.bid.value) / (2.0 * static_cast<double>(money_scale)) +
        static_cast<double>(c.fee_per_asset.value) / static_cast<double>(money_scale);
    // Do not let std::max hide NaN or a negative configured cost.
    if (!std::isfinite(cfg.cost_per_asset) || cfg.cost_per_asset < 0)
        return fail(Status::invalid);
    if (c.market_cost_floor)
        cfg.cost_per_asset = std::max(cfg.cost_per_asset, touch);
    const auto q = robust_target(current, f, cfg, c.step);
    if (!q)
        return fail(q.status);
    const auto floor_div = [](std::int64_t n, std::int64_t d) {
        return n / d - (n % d < 0 ? 1 : 0);
    };
    const auto anchor = ((current.value % c.step.value) + c.step.value) % c.step.value;
    p.lower = {anchor - floor_div(cap + anchor, c.step.value) * c.step.value};
    p.upper = {anchor + floor_div(cap - anchor, c.step.value) * c.step.value};
    p.target = p.candidate = q.value;
    p.cost_per_asset = cfg.cost_per_asset;
    p.curvature = cfg.risk_aversion * f.variance;
    p.objective = target_objective(q.value, current, f, cfg);
    p.status = Status::ok;
    const auto flag = [&](TargetConstraint v) {
        p.active_constraints |= static_cast<std::uint32_t>(v);
    };
    if (p.curvature == 0)
        flag(TargetConstraint::zero_curvature);
    if (q.value == p.lower)
        flag(TargetConstraint::lower);
    if (q.value == p.upper)
        flag(TargetConstraint::upper);
    const bool boundary = q.value == p.lower || q.value == p.upper;
    if (boundary) {
        if (cap == c.target.limit.value)
            flag(TargetConstraint::configured);
        if (cap == c.risk.max_position.value)
            flag(TargetConstraint::position);
        if (cap == c.risk.max_notional.value / o.ask.value)
            flag(TargetConstraint::notional);
        const auto liquid = static_cast<std::int64_t>(
            std::min(std::floor(c.risk.max_top_participation *
                                static_cast<double>(std::min(o.bid_size.value, o.ask_size.value))),
                     static_cast<double>(max_policy_quantity)));
        if (cap == liquid)
            flag(TargetConstraint::liquidity);
    }
    p.reason = TargetReason::trade;
    if (q.value == current) {
        if (boundary)
            p.reason = TargetReason::boundary_hold;
        else if (current.value == 0 && std::abs(f.mean_change) <= f.ambiguity)
            p.reason = TargetReason::ambiguity_band;
        else {
            const double derivative = f.mean_change -
                                      (current.value > 0   ? f.ambiguity
                                       : current.value < 0 ? -f.ambiguity
                                                           : 0.0) -
                                      p.curvature * static_cast<double>(current.value);
            const bool continuous_hold =
                current.value == 0 ? std::abs(f.mean_change) <= f.ambiguity + cfg.cost_per_asset
                                   : std::abs(derivative) <= cfg.cost_per_asset;
            p.reason = continuous_hold ? TargetReason::cost_band : TargetReason::discrete_hold;
        }
    }
    return p;
}
TargetPublication inspect_target(TargetPublication p, Time now) noexcept {
    p.evaluated = now;
    if (p.status == Status::ok && now.value < p.created.value) {
        p.status = Status::future;
        p.reason = TargetReason::future_input;
    } else if (p.status == Status::ok && now.value > p.valid_until.value) {
        p.status = Status::stale;
        p.reason = TargetReason::expired;
    }
    return p;
}
void target_report(std::ostream& out, const TargetPublication& p) {
    out << "{\"schema\":" << target_publication_schema << ",\"decision_id\":" << p.decision_id
        << ",\"status\":" << static_cast<unsigned>(p.status)
        << ",\"reason\":" << static_cast<unsigned>(p.reason)
        << ",\"active_constraints\":" << p.active_constraints << ",\"current\":" << p.current.value
        << ",\"candidate\":" << p.candidate.value << ",\"target\":" << p.target.value
        << ",\"lower\":" << p.lower.value << ",\"upper\":" << p.upper.value
        << ",\"step\":" << p.step.value << ",\"created\":" << p.created.value
        << ",\"evaluated\":" << p.evaluated.value << ",\"valid_until\":" << p.valid_until.value
        << ",\"horizon\":" << p.horizon.value << ",\"model_version\":" << p.model_version
        << ",\"basis_session\":" << p.basis.identity.session
        << ",\"basis_generation\":" << p.basis.identity.generation
        << ",\"basis_instrument\":" << p.basis.identity.instrument
        << ",\"basis_sequence\":" << p.basis.sequence
        << ",\"basis_available\":" << p.basis.available.value
        << ",\"basis_exchange\":" << p.basis.exchange.value
        << ",\"basis_quality\":" << static_cast<unsigned>(p.basis.quality)
        << ",\"basis_full_snapshot\":" << (p.basis.full_snapshot ? "true" : "false")
        << ",\"objective\":" << p.objective << ",\"cost_per_asset\":" << p.cost_per_asset
        << ",\"curvature\":" << p.curvature << '}';
}
} // namespace research
