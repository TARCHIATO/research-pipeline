#include "research/unit_transform.hpp"
#include <cmath>
#include <limits>
#include <numeric>
namespace research {
namespace {
__extension__ typedef unsigned __int128 Wide;
bool valid(Rational r) noexcept {
    return r.numerator > 0 && r.denominator > 0 && r.numerator <= 1'000'000'000 &&
           r.denominator <= 1'000'000'000;
}
Rational price_ratio(UnitTransform s) noexcept {
    return {s.money.numerator * s.quantity.denominator, s.money.denominator * s.quantity.numerator};
}
Result<std::int64_t> apply(std::int64_t value, Rational r) noexcept {
    if (r.numerator == 0 || r.denominator == 0)
        return {{}, Status::invalid};
    const auto magnitude = value < 0 ? static_cast<std::uint64_t>(-(value + 1)) + 1
                                     : static_cast<std::uint64_t>(value);
    const auto product = static_cast<Wide>(magnitude) * r.numerator;
    if (product % r.denominator != 0)
        return {{}, Status::unsupported};
    const auto out = product / r.denominator;
    const auto limit = static_cast<Wide>(INT64_MAX) + (value < 0 ? 1 : 0);
    if (out > limit)
        return {{}, Status::overflow};
    if (value < 0 && out == static_cast<Wide>(INT64_MAX) + 1)
        return {INT64_MIN, Status::ok};
    return {value < 0 ? -static_cast<std::int64_t>(out) : static_cast<std::int64_t>(out),
            Status::ok};
}
struct Scaling {
    Status status{Status::ok};
    void integer(std::int64_t& value, Rational r) noexcept {
        if (status != Status::ok)
            return;
        const auto out = apply(value, r);
        if (!out) {
            status = out.status;
            return;
        }
        value = out.value;
    }
    void number(double& v, long double factor) noexcept {
        if (status != Status::ok)
            return;
        if (!std::isfinite(v) || !std::isfinite(factor) || factor <= 0) {
            status = Status::invalid;
            return;
        }
        const auto value = static_cast<long double>(v) * factor;
        if (!std::isfinite(value) || std::abs(value) > std::numeric_limits<double>::max()) {
            status = Status::overflow;
            return;
        }
        const auto narrowed = static_cast<double>(value);
        if (v != 0 && narrowed == 0) {
            status = Status::overflow;
            return;
        }
        v = narrowed;
    }
};
} // namespace
Result<std::int64_t> exact_scale(std::int64_t value, Rational r) noexcept {
    if (!valid(r))
        return {{}, Status::invalid};
    return apply(value, r);
}
Result<SourceConfig> rescale_source_config(const SourceConfig& original, UnitTransform s,
                                           std::uint64_t experiment) noexcept {
    if (!valid_cost_runtime(original.account.cost_runtime, original.account.tracking.mode,
                            original.account.forecast.horizon, original.account.fee_per_asset))
        return {{}, Status::invalid};
    if (original.account.risk_control.enabled || original.account.published_forecast.enabled)
        return {{}, Status::unsupported};
    if (!valid(s.money) || !valid(s.quantity) || s.tick_divisor == 0 || s.lot_divisor == 0 ||
        experiment == 0 || experiment == original.native.units.experiment)
        return {{}, Status::invalid};
    for (const auto value :
         {original.native.macro.c0, original.native.macro.tau_min_ms,
          original.native.macro.tau_max_ms, original.native.macro.tau_denominator_epsilon,
          original.native.macro.micro_variance_floor, original.native.macro.noise_base,
          original.native.macro.directional_threshold, original.native.macro.volatility_threshold,
          original.native.macro.trading_seconds_per_year, original.native.units.year.value,
          original.native.units.window_ticks, original.account.risk.max_top_participation})
        if (!std::isfinite(value))
            return {{}, Status::invalid};
    auto c = original;
    Scaling w{};
    const auto pr = price_ratio(s);
    const long double a = static_cast<long double>(s.money.numerator) / s.money.denominator,
                      b = static_cast<long double>(s.quantity.numerator) / s.quantity.denominator,
                      p = a / b;
    auto& account = c.account;
    for (auto* x : {&account.initial_cash.value, &account.drawdown_limit.value,
                    &account.risk.max_notional.value, &account.capital.max_cash_debt.value})
        w.integer(*x, s.money);
    for (auto* x : {&account.quantity_step.value, &account.target.limit.value,
                    &account.risk.max_position.value, &account.tracking.max_child.value,
                    &account.capital.max_short.value})
        w.integer(*x, s.quantity);
    w.integer(account.decision_policy.fixed_sign_size.value, s.quantity);
    w.integer(account.fee_per_asset.value, pr);
    w.number(account.forecast.imbalance_coefficient, p);
    w.number(account.forecast.variance, p * p);
    w.number(account.forecast.ambiguity, p);
    w.number(account.target.cost_per_asset, p);
    w.number(account.target.risk_aversion, 1 / a);
    if (account.cost_runtime.enabled) {
        auto& m = account.cost_runtime.model;
        for (auto* x : {&m.buy_entry_extra, &m.sell_entry_extra, &m.buy_exit_extra,
                        &m.sell_exit_extra, &m.readjustment, &m.short_borrow_per_asset_second})
            w.number(*x, p);
        w.integer(m.fee_per_asset.value, pr);
    }
    auto& n = c.native;
    w.integer(n.bridge.tick_size.value, pr);
    w.integer(n.bridge.tick_size.value, {1, s.tick_divisor});
    w.integer(n.bridge.lot_size.value, s.quantity);
    w.integer(n.bridge.lot_size.value, {1, s.lot_divisor});
    w.integer(n.bridge.price_origin.value, {s.tick_divisor, 1});
    n.units.tick = n.bridge.tick_size;
    n.units.lot = n.bridge.lot_size;
    w.number(n.units.window_ticks, s.tick_divisor);
    w.number(n.units.maximum_sigma.value, p);
    n.units.experiment = experiment;
    const auto hjb =
        dimensional::rescale_config(n.hjb, {static_cast<double>(a), static_cast<double>(b)});
    if (!hjb)
        return {{}, hjb.status};
    n.hjb = hjb.value;
    if (w.status != Status::ok)
        return {{}, w.status};
    const auto old_curvature =
        original.account.target.risk_aversion * original.account.forecast.variance;
    const auto new_curvature = c.account.target.risk_aversion * c.account.forecast.variance;
    if (!std::isfinite(old_curvature) || !std::isfinite(new_curvature) ||
        (original.account.target.risk_aversion > 0 && original.account.forecast.variance > 0 &&
         old_curvature == 0) ||
        (c.account.target.risk_aversion > 0 && c.account.forecast.variance > 0 &&
         new_curvature == 0))
        return {{}, Status::overflow};
    for (const auto q :
         {account.quantity_step.value, account.target.limit.value, account.risk.max_position.value,
          account.tracking.max_child.value, account.capital.max_short.value})
        if (q < 0 || q > max_policy_quantity)
            return {{}, Status::infeasible};
    if (account.quantity_step.value <= 0 || account.tracking.max_child.value <= 0 ||
        account.tracking.max_child.value % account.quantity_step.value != 0 ||
        n.bridge.tick_size.value <= 0 || n.bridge.lot_size.value <= 0)
        return {{}, Status::incompatible};
    return {c, Status::ok};
}
Result<Event> rescale_event(const Event& original, UnitTransform s) noexcept {
    if (original.kind == EventKind::risk_update)
        return {{}, Status::unsupported};
    if (!valid(s.money) || !valid(s.quantity) || original.kind < EventKind::observation ||
        (original.kind > EventKind::epoch_commit && original.kind != EventKind::cost_update))
        return {{}, Status::invalid};
    auto e = original;
    Scaling w{};
    const auto p = price_ratio(s);
    switch (e.kind) {
    case EventKind::observation:
        w.integer(e.observation.bid.value, p);
        w.integer(e.observation.ask.value, p);
        w.integer(e.observation.bid_size.value, s.quantity);
        w.integer(e.observation.ask_size.value, s.quantity);
        break;
    case EventKind::submit:
        w.integer(e.order.quantity.value, s.quantity);
        break;
    case EventKind::fill:
        w.integer(e.fill.quantity.value, s.quantity);
        w.integer(e.fill.price.value, p);
        w.integer(e.fill.fees.value, s.money);
        break;
    case EventKind::fill_correction:
        w.integer(e.correction.quantity.value, s.quantity);
        w.integer(e.correction.price.value, p);
        w.integer(e.correction.fees.value, s.money);
        break;
    case EventKind::cash_posting:
        w.integer(e.cash.amount.value, s.money);
        break;
    case EventKind::order_closure:
        w.integer(e.closure.expected_filled.value, s.quantity);
        break;
    case EventKind::account_reconciliation:
        w.integer(e.reconciliation.cash.value, s.money);
        w.integer(e.reconciliation.fees.value, s.money);
        w.integer(e.reconciliation.financing.value, s.money);
        w.integer(e.reconciliation.position.value, s.quantity);
        break;
    case EventKind::cost_update: {
        auto& m = e.cost_update.model;
        const long double factor = static_cast<long double>(p.numerator) / p.denominator;
        w.number(m.buy_entry_extra, factor);
        w.number(m.sell_entry_extra, factor);
        w.number(m.buy_exit_extra, factor);
        w.number(m.sell_exit_extra, factor);
        w.number(m.readjustment, factor);
        w.number(m.short_borrow_per_asset_second, factor);
        w.integer(m.fee_per_asset.value, p);
        break;
    }
    case EventKind::borrow_update:
        w.integer(e.borrow.max_short.value, s.quantity);
        break;
    case EventKind::native_control:
        w.integer(e.native.maximum_delta.value, s.quantity);
        break;
    case EventKind::parent_start:
        w.integer(e.parent.quantity.value, s.quantity);
        break;
    default:
        break;
    }
    return w.status == Status::ok ? Result<Event>{e, Status::ok} : Result<Event>{{}, w.status};
}
} // namespace research
