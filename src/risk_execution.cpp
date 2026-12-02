#include "research/risk_execution.hpp"
#include <algorithm>
#include <cmath>
namespace research::risk_execution {
namespace {
std::int64_t floor_div(std::int64_t x, std::int64_t h) noexcept {
    return x / h - (x % h < 0);
}
bool reducing(const Account& a, Side side, Quantity q) noexcept {
    std::int64_t hi{}, lo{};
    if (!checked_add(a.position.value, a.pending_buy.value, hi) ||
        !checked_sub(a.position.value, a.pending_sell.value, lo))
        return false;
    return side == Side::buy ? hi < 0 && q.value <= -hi : lo > 0 && q.value <= lo;
}
bool working(OrderState s) noexcept {
    return s == OrderState::submitted || s == OrderState::accepted ||
           s == OrderState::cancel_pending || s == OrderState::reconciliation_required;
}
} // namespace
Status validate(const Config& c) noexcept {
    const auto& p = c.policy;
    if (risk_budget::validate(c.budget) != Status::ok || !c.closure_source ||
        p.tracking.mode != Mode::directional || !default_decision_policy(p.selection))
        return Status::unsupported;
    if (p.step.value <= 0 || p.step.value > max_policy_quantity ||
        p.tracking.max_child.value <= 0 || p.tracking.max_child.value > max_policy_quantity ||
        p.tracking.max_child.value % p.step.value || p.target.limit.value < 0 ||
        p.target.limit.value > max_policy_quantity || !std::isfinite(p.target.risk_aversion) ||
        p.target.risk_aversion < 0 || p.costs.fee_per_asset.value < 0)
        return Status::invalid;
    return Status::ok;
}
View inspect(const Config& c, const Account& a, const Observation& o, const risk_budget::Inputs& x,
             Time now) noexcept {
    View v{};
    v.status = validate(c);
    if (v.status != Status::ok)
        return v;
    v.risk = risk_budget::assess(c.budget, a, o, x, now);
    v.status = v.risk.status;
    if (v.status != Status::ok)
        return v;
    const auto resolved = resolve_costs(o, x.risk_horizon, c.policy.target.cost_per_asset,
                                        c.policy.costs, Mode::directional);
    if (resolved.status != Status::ok) {
        v.status = resolved.status;
        return v;
    }
    const auto legacy = position_limit(o, c.policy.risk);
    if (!legacy) {
        v.status = legacy.status;
        return v;
    }
    using ledger_detail::SignedWide;
    const auto touch = (static_cast<SignedWide>(o.ask.value - o.bid.value) + 1) / 2 +
                       c.policy.costs.fee_per_asset.value;
    if (touch > INT64_MAX) {
        v.status = Status::overflow;
        return v;
    }
    if (x.liquidation_cost.value < touch) {
        v.status = Status::incompatible;
        return v;
    }
    const auto top = static_cast<std::int64_t>(
        static_cast<SignedWide>(std::min(o.bid_size.value, o.ask_size.value)) *
        c.budget.top_participation_ppm / risk_budget::ppm);
    v.operational = {std::min({legacy.value.value, c.policy.target.limit.value, top})};
    v.lower = {std::max(v.risk.lower.value, -v.operational.value)};
    v.upper = {std::min(v.risk.upper.value, v.operational.value)};
    const auto legacy_top = static_cast<std::int64_t>(
        std::min(std::floor(c.policy.risk.max_top_participation *
                            static_cast<double>(std::min(o.bid_size.value, o.ask_size.value))),
                 static_cast<double>(max_policy_quantity)));
    v.child = {std::min({c.policy.tracking.max_child.value, c.budget.max_child.value,
                         v.risk.liquidation_capacity.value, top, legacy_top})};
    v.breached = v.risk.breached;
    if (v.risk.committed_lower.value < -v.operational.value ||
        v.risk.committed_upper.value > v.operational.value)
        v.breached |= operational_constraint;
    return v;
}
Admission admit(const Config& c, const Account& a, const Observation& o,
                const risk_budget::Inputs& x, Time now, const Permission& p, Side side, Quantity q,
                Quantity used) noexcept {
    Admission result{};
    result.before = inspect(c, a, o, x, now);
    result.status = result.before.status;
    if (result.status != Status::ok)
        return result;
    if ((side != Side::buy && side != Side::sell) || q.value <= 0 ||
        q.value > max_policy_quantity || q.value % c.policy.step.value || used.value < 0) {
        result.status = Status::invalid;
        return result;
    }
    result.reducing = reducing(a, side, q);
    if (!(result.reducing ? p.may_reduce : p.may_increase)) {
        result.status = Status::unavailable;
        return result;
    }
    if (q.value > result.before.child.value ||
        used.value > result.before.risk.liquidation_capacity.value ||
        q.value > result.before.risk.liquidation_capacity.value - used.value) {
        result.status = Status::infeasible;
        return result;
    }
    const auto proposal = reserve_proposal(a, side, q, side == Side::buy ? o.ask : o.bid,
                                           c.policy.costs.fee_per_asset);
    if (!proposal) {
        result.status = proposal.status;
        return result;
    }
    result.after = inspect(c, proposal.value, o, x, now);
    result.status = result.after.status;
    if (result.status != Status::ok)
        return result;
    if (!admissible_capital(result.before.risk.capital_state, result.after.risk.capital_state,
                            result.reducing)) {
        result.status = Status::infeasible;
        return result;
    }
    if (result.before.breached == 0) {
        result.status = result.after.breached == 0 ? Status::ok : Status::infeasible;
        return result;
    }
    // An exception only for aggregate reductions that cannot cross flat under
    // any combination of live fills. Freeze the pre-order model's reference
    // limits; fees may lower its capital basis even while exposure decreases.
    if (!result.reducing) {
        result.status = Status::infeasible;
        return result;
    }
    result.frozen_reference = true;
    const bool endpoint_safe =
        side == Side::sell
            ? result.after.risk.committed_lower.value >= 0 &&
                  result.after.risk.committed_upper == result.before.risk.committed_upper
            : result.after.risk.committed_upper.value <= 0 &&
                  result.after.risk.committed_lower == result.before.risk.committed_lower;
    if (!endpoint_safe ||
        result.after.risk.worst_absolute.value > result.before.risk.worst_absolute.value)
        result.status = Status::infeasible;
    return result;
}
namespace {
Plan finish_plan(Plan plan, const Config& c, const Account& a, const Observation& o,
                 const risk_budget::Inputs& x, Time now, const Permission& p,
                 Quantity used) noexcept {
    const auto h = c.policy.step.value;
    const auto desired = plan.target.value - a.position.value;
    if (!desired) {
        plan.cancel_buys = a.pending_buy.value != 0;
        plan.cancel_sells = a.pending_sell.value != 0;
        plan.reason = Reason::hold;
        return plan;
    }
    const bool buy = desired > 0;
    const auto same = buy ? a.pending_buy.value : a.pending_sell.value,
               opposite = buy ? a.pending_sell.value : a.pending_buy.value;
    const auto magnitude = std::abs(desired);
    if (opposite || same > magnitude) {
        plan.cancel_buys = (!buy && opposite > 0) || (buy && same > magnitude);
        plan.cancel_sells = (buy && opposite > 0) || (!buy && same > magnitude);
        plan.reason = Reason::waiting;
        return plan;
    }
    if (plan.view.breached) {
        if (a.pending_buy.value > 0 && plan.view.risk.committed_upper.value > 0)
            plan.cancel_buys = true;
        if (a.pending_sell.value > 0 && plan.view.risk.committed_lower.value < 0)
            plan.cancel_sells = true;
        if (plan.cancel_buys || plan.cancel_sells) {
            plan.reason = Reason::waiting;
            return plan;
        }
    }
    if (used.value < 0) {
        plan.status = Status::invalid;
        return plan;
    }
    auto maximum = std::min({magnitude - same, plan.view.child.value,
                             std::max<std::int64_t>(0, plan.view.risk.liquidation_capacity.value -
                                                           used.value)}) /
                   h;
    std::int64_t lo{}, hi = maximum;
    while (lo < hi) {
        auto mid = lo + (hi - lo + 1) / 2;
        auto v = admit(c, a, o, x, now, p, buy ? Side::buy : Side::sell, {mid * h}, used);
        if (v.status == Status::ok)
            lo = mid;
        else
            hi = mid - 1;
    }
    plan.suggested = {(buy ? 1 : -1) * lo * h};
    if (!lo)
        plan.reason = used.value >= plan.view.risk.liquidation_capacity.value ? Reason::quota
                                                                              : Reason::permission;
    else
        plan.reason = plan.fallback || plan.view.breached ? Reason::reduction : Reason::trade;
    return plan;
}
} // namespace
Plan track(const Config& c, const Account& a, Quantity target, const Observation& o,
           const risk_budget::Inputs& x, Time now, const Permission& p, Quantity used) noexcept {
    Plan plan{};
    plan.cancel_buys = a.pending_buy.value != 0;
    plan.cancel_sells = a.pending_sell.value != 0;
    plan.view = inspect(c, a, o, x, now);
    plan.status = plan.view.status;
    if (plan.status != Status::ok)
        return plan;
    const auto h = c.policy.step.value, anchor = ((a.position.value % h) + h) % h;
    plan.lower = {anchor - floor_div(anchor - plan.view.lower.value, h) * h};
    plan.upper = {anchor + floor_div(plan.view.upper.value - anchor, h) * h};
    if (plan.lower.value > plan.upper.value) {
        const auto r = a.position.value % h;
        if (std::abs(r) >= std::abs(a.position.value)) {
            plan.status = Status::infeasible;
            plan.reason = Reason::grid_residual;
            return plan;
        }
        plan.target = {r};
        plan.fallback = true;
    } else
        plan.target = {std::clamp(target.value, plan.lower.value, plan.upper.value)};
    plan.cancel_buys = plan.cancel_sells = false;
    return finish_plan(plan, c, a, o, x, now, p, used);
}
Result<Account> without_reservation(const Account& a, const OrderRecord& o) noexcept {
    auto out = a;
    const auto q = o.request.quantity.value - o.filled.value;
    if (q <= 0)
        return {{}, Status::invalid};
    auto& pending = o.request.side == Side::buy ? out.pending_buy : out.pending_sell;
    auto& cash = o.request.side == Side::buy ? out.pending_buy_cash : out.pending_sell_cash;
    auto& fees = o.request.side == Side::buy ? out.pending_buy_fees : out.pending_sell_fees;
    std::int64_t n{}, f{};
    if (!checked_mul(q, o.reserve_price.value, n) || !checked_mul(q, o.reserve_fee.value, f) ||
        pending.value < q || cash.value < n || fees.value < f)
        return {{}, Status::invalid};
    pending.value -= q;
    cash.value -= n;
    fees.value -= f;
    update_reserve_bounds(out, o.request.side, -q, o.reserve_price, o.reserve_fee);
    return {out, Status::ok};
}
Plan choose(const Config& c, const Account& a, const Forecast& f, const Observation& o,
            const risk_budget::Inputs& x, Time now, const Permission& p, Quantity used) noexcept {
    Plan plan{};
    plan.cancel_buys = a.pending_buy.value != 0;
    plan.cancel_sells = a.pending_sell.value != 0;
    plan.view = inspect(c, a, o, x, now);
    plan.status = plan.view.status;
    if (plan.status != Status::ok) {
        plan.reason = Reason::unavailable;
        return plan;
    }
    plan.base = cost_decision(a, f, o, now, p, c.policy);
    const bool grid_fallback =
        plan.base.policy.status == Status::infeasible && plan.view.breached != 0;
    if ((!grid_fallback && plan.base.policy.status != Status::ok) ||
        plan.base.costs.status != Status::ok) {
        plan.status = plan.base.policy.status;
        return plan;
    }
    const auto h = c.policy.step.value, anchor = ((a.position.value % h) + h) % h;
    plan.lower = {anchor - floor_div(anchor - plan.view.lower.value, h) * h};
    plan.upper = {anchor + floor_div(plan.view.upper.value - anchor, h) * h};
    plan.status = Status::ok;
    plan.cancel_buys = plan.cancel_sells = false;
    if (plan.lower.value > plan.upper.value) {
        const auto residual = a.position.value % h;
        if (std::abs(residual) >= std::abs(a.position.value)) {
            plan.status = Status::infeasible;
            plan.reason = Reason::grid_residual;
            plan.cancel_buys = a.pending_buy.value != 0;
            plan.cancel_sells = a.pending_sell.value != 0;
            return plan;
        }
        plan.target = {residual};
        plan.fallback = true;
    } else
        plan.target = {
            std::clamp(plan.base.policy.target.value, plan.lower.value, plan.upper.value)};
    plan.objective =
        cost_objective(plan.target, a.position, f, c.policy.target.risk_aversion, plan.base.costs);
    if (!std::isfinite(plan.objective)) {
        plan.status = Status::overflow;
        return plan;
    }
    return finish_plan(plan, c, a, o, x, now, p, used);
}

Status Session::advance_clock(Time now) noexcept {
    if (now.value < now_.value)
        return Status::future;
    now_ = now;
    return Status::ok;
}
Quantity Session::capacity_used(Time now, std::uint64_t exclude) const noexcept {
    std::int64_t total{};
    deliveries_.for_each([&](std::uint64_t id, const Delivery& d) {
        if (id == exclude)
            return;
        const bool expired =
            d.terminal && now.value >= d.terminal_at.value &&
            now.value - d.terminal_at.value > config_.budget.liquidation_horizon.value;
        if (!expired)
            total += d.charge.value;
    });
    return {total};
}
void Session::cancel_selected() noexcept {
    ledger_.for_each_order([&](std::uint64_t id, const OrderRecord& o) {
        if (!working(o.state))
            return;
        const auto* d = deliveries_.find(id);
        const bool expired = d && now_.value > d->deadline.value;
        const bool superseded = d && !d->transmitted && d->context != context_;
        const bool cancel = expired || superseded || plan_.status != Status::ok ||
                            (o.request.side == Side::buy ? plan_.cancel_buys : plan_.cancel_sells);
        if (cancel) {
            const auto s = ledger_.request_cancel(id);
            if (s != Status::ok && s != Status::duplicate)
                fault_ = s;
        }
    });
}
void Session::refresh(Time now) noexcept {
    if (!known_ || fault_ != Status::ok) {
        plan_ = {};
        plan_.status = fault_ == Status::ok ? Status::unavailable : fault_;
    } else
        plan_ = choose(config_, ledger_.account(), forecast_, observation_, inputs_, now,
                       permission_, capacity_used(now));
    // A reduced volume forecast also fences orders already reserved.
    if (plan_.status == Status::ok &&
        capacity_used(now).value > plan_.view.risk.liquidation_capacity.value) {
        plan_.cancel_buys = ledger_.account().pending_buy.value != 0;
        plan_.cancel_sells = ledger_.account().pending_sell.value != 0;
        plan_.suggested = {};
        plan_.reason = Reason::quota;
    }
    cancel_selected();
}
Status Session::update(const Observation& o, const Forecast& f, const risk_budget::Inputs& x,
                       const Permission& p, Time now) noexcept {
    auto s = advance_clock(now);
    if (s != Status::ok)
        return s;
    if (observation_.stamp.sequence != 0 &&
        (o.stamp.available.value < observation_.stamp.available.value ||
         o.stamp.sequence < observation_.stamp.sequence ||
         (o.stamp.sequence == observation_.stamp.sequence && o != observation_))) {
        fault_ = Status::conflict;
        refresh(now);
        return fault_;
    }
    if (context_ == UINT64_MAX) {
        fault_ = Status::overflow;
        refresh(now);
        return fault_;
    }
    ++context_;
    const auto used = capacity_used(now);
    auto candidate = choose(config_, account(), f, o, x, now, p, used);
    if (fault_ != Status::ok) {
        candidate.status = fault_;
        candidate.suggested = {};
    }
    if (candidate.status != Status::ok) {
        known_ = false;
        plan_ = candidate;
        cancel_selected();
        return candidate.status;
    }
    observation_ = o;
    forecast_ = f;
    inputs_ = x;
    permission_ = p;
    known_ = true;
    plan_ = candidate;
    if (used.value > plan_.view.risk.liquidation_capacity.value) {
        plan_.cancel_buys = account().pending_buy.value != 0;
        plan_.cancel_sells = account().pending_sell.value != 0;
        plan_.suggested = {};
        plan_.reason = Reason::quota;
    }
    cancel_selected();
    return plan_.status;
}
Status Session::tick(Time now) noexcept {
    auto s = advance_clock(now);
    if (s == Status::ok)
        refresh(now);
    return s == Status::ok ? plan_.status : s;
}
Result<OrderRequest> Session::reserve(Quantity delta, Time now) noexcept {
    auto s = advance_clock(now);
    if (s != Status::ok)
        return {{}, s};
    refresh(now);
    if (plan_.status != Status::ok)
        return {{}, plan_.status};
    if (delta.value == 0 || delta.value == INT64_MIN ||
        (delta.value > 0) != (plan_.suggested.value > 0) ||
        std::abs(delta.value) > std::abs(plan_.suggested.value))
        return {{}, Status::infeasible};
    const Side side = delta.value > 0 ? Side::buy : Side::sell;
    const Quantity q{std::abs(delta.value)};
    auto gate = admit(config_, account(), observation_, inputs_, now, permission_, side, q,
                      capacity_used(now));
    if (gate.status != Status::ok)
        return {{}, gate.status};
    if (!deliveries_.has_room() || next_order_ == UINT64_MAX)
        return {{}, Status::capacity};
    OrderRequest request{next_order_ + 1, context_, config_.budget.identity, side, q, now, 0};
    s = ledger_.submit(request, side == Side::buy ? observation_.ask : observation_.bid,
                       config_.policy.costs.fee_per_asset);
    if (s != Status::ok)
        return {{}, s};
    const auto expiry = [&](Time t) {
        return config_.budget.input_ttl.value > UINT64_MAX - t.value
                   ? UINT64_MAX
                   : t.value + config_.budget.input_ttl.value;
    };
    const Time deadline{
        std::min({forecast_.valid_until.value, inputs_.valid_until.value, expiry(inputs_.available),
                  expiry(inputs_.basis.available), expiry(observation_.stamp.available)})};
    if (!deliveries_.insert(request.id, {context_, q, {}, {}, deadline, false, false, false})) {
        fault_ = Status::capacity;
        refresh(now);
        return {{}, fault_};
    }
    ++next_order_;
    refresh(now);
    return {request, Status::ok};
}
Status Session::transmit(std::uint64_t id, Time now) noexcept {
    auto s = advance_clock(now);
    if (s != Status::ok)
        return s;
    refresh(now);
    auto* d = deliveries_.find(id);
    const auto* order = ledger_.order(id);
    if (!d || !order)
        return Status::unknown_order;
    if (d->transmitted)
        return Status::duplicate;
    if (d->context != context_) {
        const auto ignored = ledger_.request_cancel(id);
        (void)ignored;
        return Status::stale;
    }
    if (now.value > d->deadline.value)
        return Status::stale;
    if (order->state != OrderState::submitted || order->filled.value != 0)
        return Status::wrong_state;
    if (plan_.status != Status::ok)
        return plan_.status;
    if ((order->request.side == Side::buy && order->reserve_price.value < observation_.ask.value) ||
        (order->request.side == Side::sell && order->reserve_price.value > observation_.bid.value))
        return Status::stale;
    auto before = account();
    const auto q = order->request.quantity;
    auto& pending = order->request.side == Side::buy ? before.pending_buy : before.pending_sell;
    auto& cash =
        order->request.side == Side::buy ? before.pending_buy_cash : before.pending_sell_cash;
    auto& fees =
        order->request.side == Side::buy ? before.pending_buy_fees : before.pending_sell_fees;
    std::int64_t n{}, fee{};
    if (!checked_mul(q.value, order->reserve_price.value, n) ||
        !checked_mul(q.value, order->reserve_fee.value, fee))
        return Status::overflow;
    pending.value -= q.value;
    cash.value -= n;
    fees.value -= fee;
    update_reserve_bounds(before, order->request.side, -q.value, order->reserve_price,
                          order->reserve_fee);
    auto gate = admit(config_, before, observation_, inputs_, now, permission_, order->request.side,
                      q, capacity_used(now, id));
    if (gate.status != Status::ok) {
        const auto ignored = ledger_.request_cancel(id);
        (void)ignored;
        return gate.status;
    }
    d->transmitted = true;
    return Status::ok;
}
void Session::terminal(std::uint64_t id, Time now) noexcept {
    if (auto* d = deliveries_.find(id)) {
        d->terminal = true;
        d->terminal_at = now;
    }
}
Status Session::accept(std::uint64_t id, Time now) noexcept {
    auto s = advance_clock(now);
    if (s != Status::ok)
        return s;
    s = ledger_.accept(id);
    if (s == Status::ok) {
        if (auto* d = deliveries_.find(id))
            d->transmitted = true;
        refresh(now);
    }
    return s;
}
Status Session::reject(std::uint64_t id, Time now) noexcept {
    auto s = advance_clock(now);
    if (s != Status::ok)
        return s;
    s = ledger_.reject(id);
    if (s == Status::ok) {
        terminal(id, now);
        refresh(now);
    }
    return s;
}
Status Session::request_cancel(std::uint64_t id, Time now) noexcept {
    auto s = advance_clock(now);
    if (s != Status::ok)
        return s;
    s = ledger_.request_cancel(id);
    if (s == Status::ok)
        refresh(now);
    return s;
}
Status Session::cancel_ack(std::uint64_t id, Time effective, Time now) noexcept {
    auto s = advance_clock(now);
    if (s != Status::ok)
        return s;
    auto* d = deliveries_.find(id);
    const auto* o = ledger_.order(id);
    if (!d || !o)
        return Status::unknown_order;
    if (d->cancel_ack)
        return d->cancel_effective == effective ? Status::duplicate : Status::conflict;
    if (o->state != OrderState::cancel_pending || effective.value < o->request.sent.value ||
        effective.value < o->last_fill_exchange.value || effective.value > now.value)
        return Status::wrong_state;
    d->cancel_ack = true;
    d->cancel_effective = effective;
    refresh(now);
    return Status::ok;
}
Status Session::fill(const Fill& f) noexcept {
    auto s = advance_clock(f.available);
    if (s != Status::ok)
        return s;
    s = ledger_.apply(f);
    if (s != Status::ok)
        return s;
    if (auto* d = deliveries_.find(f.order_id)) {
        d->transmitted = true;
        if (d->cancel_ack && f.exchange.value > d->cancel_effective.value)
            fault_ = Status::conflict;
        const auto* o = ledger_.order(f.order_id);
        if (d->terminal || o->filled == o->request.quantity)
            terminal(f.order_id, f.available);
    }
    refresh(f.available);
    return Status::ok;
}
Status Session::close(const OrderClosure& c) noexcept {
    auto s = advance_clock(c.available);
    if (s != Status::ok)
        return s;
    auto* d = deliveries_.find(c.order_id);
    if (!d)
        return Status::unknown_order;
    if (d->cancel_ack && c.through_exchange.value < d->cancel_effective.value)
        return Status::conflict;
    s = ledger_.close(c, config_.closure_source);
    if (s == Status::ok) {
        terminal(c.order_id, c.available);
        refresh(c.available);
    }
    return s;
}
} // namespace research::risk_execution
