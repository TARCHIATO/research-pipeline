#include "research/liquidation_schedule.hpp"
#include <algorithm>
#include <cstdlib>
namespace research::liquidation_schedule {
namespace {
bool add(Time t, Duration d, Time& out) noexcept {
    if (d.value > UINT64_MAX - t.value)
        return false;
    out = {t.value + d.value};
    return true;
}
bool release_at(Time terminal, Duration h, Time& out) noexcept {
    return h.value < UINT64_MAX - terminal.value && (out = {terminal.value + h.value + 1}, true);
}
struct Later {
    bool operator()(const Release& a, const Release& b) const noexcept {
        return a.at.value > b.at.value;
    }
};
bool push(Workspace& w, Release r) noexcept {
    if (w.heap_size == w.heap.size())
        return false;
    w.heap[w.heap_size++] = r;
    std::push_heap(w.heap.begin(), w.heap.begin() + static_cast<std::ptrdiff_t>(w.heap_size),
                   Later{});
    return true;
}
Release pop(Workspace& w) noexcept {
    std::pop_heap(w.heap.begin(), w.heap.begin() + static_cast<std::ptrdiff_t>(w.heap_size),
                  Later{});
    return w.heap[--w.heap_size];
}
void expire(Workspace& w, Time t, std::int64_t& used) noexcept {
    while (w.heap_size && w.heap[0].at.value <= t.value)
        used -= pop(w).quantity.value;
}
bool working(OrderState s) noexcept {
    return s == OrderState::submitted || s == OrderState::accepted ||
           s == OrderState::cancel_pending || s == OrderState::reconciliation_required;
}
Reason classify(Status s) noexcept {
    return s == Status::capacity   ? Reason::bounded_capacity
           : s == Status::overflow ? Reason::time_overflow
                                   : Reason::risk_or_capital;
}
Scenario simulate(unsigned which, const Input& in, const Ledger<>& seed, const Assumptions& a,
                  Workspace& w, Projection& all, std::span<Step> trace) noexcept {
    Scenario out{};
    const auto fail = [&](Status s, Reason r) {
        out.status = s;
        out.reason = r;
        out.final_cash = w.modeled.account().cash;
        out.final_fees = w.modeled.account().fees;
        out.final_financing = w.modeled.account().financing;
        return out;
    };
    w.modeled = seed;
    w.heap_size = 0;
    const auto h = in.risk.budget.liquidation_horizon;
    const auto c =
        risk_execution::inspect(in.risk, seed.account(), in.observation, in.inputs, in.now)
            .risk.liquidation_capacity.value;
    bool live = false;
    std::int64_t used{};
    for (const auto& charge : in.charges) {
        const auto* order = seed.order(charge.order);
        if (!order || charge.quantity != order->request.quantity || charge.quantity.value <= 0 ||
            charge.quantity.value > max_policy_quantity)
            return fail(Status::invalid, Reason::input);
        if (charge.terminal) {
            if (charge.terminal_at.value > in.now.value)
                return fail(Status::invalid, Reason::input);
            Time release{};
            if (release_at(charge.terminal_at, h, release)) {
                if (release.value <= in.now.value)
                    continue;
                if (!push(w, {release, charge.quantity}))
                    return fail(Status::capacity, Reason::bounded_capacity);
            }
        } else {
            if (!working(order->state))
                return fail(Status::invalid, Reason::input);
            live = true;
        }
        if (!checked_add(used, charge.quantity.value, used))
            return fail(Status::overflow, Reason::time_overflow);
    }
    if (live && !a.resolve_live)
        return fail(Status::unavailable, Reason::unresolved_live);
    if (live && !in.closure_source)
        return fail(Status::unsupported, Reason::closure_authority);
    out.resolution = in.now;
    if (live && !add(in.now, a.resolution_latency, out.resolution))
        return fail(Status::overflow, Reason::time_overflow);
    if (!a.extend_constant_model && out.resolution.value > in.valid_until.value)
        return fail(Status::stale, Reason::expired_model);
    std::uint64_t fill_id = 1, close_id = 1, order_id = 1;
    for (const auto& charge : in.charges) {
        if (charge.terminal)
            continue;
        const auto* original = w.modeled.order(charge.order);
        const auto request = original->request;
        const bool fill = request.side == Side::buy ? (which & 1U) != 0 : (which & 2U) != 0;
        Status s{};
        if (fill) {
            while (w.modeled.fill(fill_id))
                ++fill_id;
            const Quantity q{request.quantity.value - original->filled.value};
            std::int64_t fee{};
            if (!checked_mul(q.value, in.risk.policy.costs.fee_per_asset.value, fee))
                return fail(Status::overflow, Reason::risk_or_capital);
            auto exchange = out.resolution;
            if (charge.cancel_ack)
                exchange.value = std::min(exchange.value, charge.cancel_effective.value);
            s = w.modeled.apply(
                {fill_id++,
                 request.id,
                 request.identity,
                 q,
                 request.side == Side::buy ? in.observation.ask : in.observation.bid,
                 {fee},
                 exchange,
                 out.resolution});
        } else {
            while (w.modeled.closure(close_id))
                ++close_id;
            s = w.modeled.close({close_id++, in.closure_source, request.id, request.identity,
                                 original->filled, out.resolution, out.resolution},
                                in.closure_source);
        }
        if (s != Status::ok)
            return fail(s, classify(s));
        Time release{};
        if (release_at(out.resolution, h, release) && !push(w, {release, charge.quantity}))
            return fail(Status::capacity, Reason::bounded_capacity);
    }
    const auto& resolved = w.modeled.account();
    if (resolved.pending_buy.value || resolved.pending_sell.value)
        return fail(Status::invalid, Reason::input);
    out.inventory = resolved.position;
    out.inventory_defined = true;
    if (out.inventory.value == INT64_MIN)
        return fail(Status::overflow, Reason::risk_or_capital);
    out.remaining = {std::abs(out.inventory.value)};
    out.completion = out.resolution;
    auto pacer = in.pacer;
    if (in.pacing && a.extend_constant_model) {
        const auto s = pacer.publish({c}, {UINT64_MAX}, in.now);
        if (s != Status::ok)
            return fail(s, Reason::input);
    }
    Duration latency{};
    if (out.remaining.value &&
        a.additional_fill_latency.value > UINT64_MAX - in.order_latency.value)
        return fail(Status::overflow, Reason::time_overflow);
    latency = out.remaining.value
                  ? Duration{in.order_latency.value + a.additional_fill_latency.value}
                  : Duration{};
    const Duration cadence{std::max(a.minimum_interval.value, in.native_interval.value)};
    Time earliest = in.native_not_before;
    Time t = out.resolution;
    while (out.remaining.value) {
        if (out.children == a.max_children)
            return fail(Status::capacity, Reason::bounded_capacity);
        if (c <= 0)
            return fail(Status::infeasible, Reason::no_capacity);
        if (in.native_time_overflow)
            return fail(Status::overflow, Reason::time_overflow);
        const auto financial = risk_execution::track(
            in.risk, w.modeled.account(), {0}, in.observation, in.inputs, in.now,
            {OperationalState::reduce_only, Status::ok, false, true}, {});
        if (financial.status != Status::ok)
            return fail(financial.status, Reason::risk_or_capital);
        const auto max_child = std::abs(financial.suggested.value);
        if (!max_child)
            return fail(Status::infeasible, Reason::risk_or_capital);
        const auto started = t;
        std::uint32_t waits{};
        if (earliest.value > t.value) {
            t = earliest;
            waits |= cadence_wait;
        }
        expire(w, t, used);
        while (used >= c) {
            if (!w.heap_size)
                return fail(Status::overflow, Reason::quota);
            t = w.heap[0].at;
            expire(w, t, used);
            waits |= quota_wait;
        }
        if (in.pacing) {
            auto p = pacer.view(t);
            if (p.status != Status::ok)
                return fail(p.status, Reason::expired_model);
            if (!p.available.value) {
                if (p.next_status != Status::ok)
                    return fail(p.next_status, p.next_status == Status::overflow
                                                   ? Reason::time_overflow
                                                   : Reason::expired_model);
                t = p.next_unit;
                waits |= pacing_wait;
            }
        }
        expire(w, t, used);
        if (!a.extend_constant_model && t.value > in.valid_until.value)
            return fail(Status::stale, Reason::expired_model);
        auto amount = std::min({out.remaining.value, max_child, c - used});
        if (in.pacing)
            amount = std::min(amount, pacer.view(t).available.value);
        if (amount <= 0)
            return fail(Status::infeasible, Reason::quota);
        Time filled{};
        if (!add(t, latency, filled))
            return fail(Status::overflow, Reason::time_overflow);
        if (!a.extend_constant_model && filled.value > in.valid_until.value)
            return fail(Status::stale, Reason::expired_model);
        const auto side = out.inventory.value > 0 ? Side::sell : Side::buy;
        const auto gate = risk_execution::admit(
            in.risk, w.modeled.account(), in.observation, in.inputs, in.now,
            {OperationalState::reduce_only, Status::ok, false, true}, side, {amount}, {used});
        if (gate.status != Status::ok)
            return fail(gate.status, Reason::risk_or_capital);
        const auto reserve =
            stressed_price(side == Side::buy ? in.observation.ask : in.observation.bid,
                           in.broker.price_stress_ppm, side);
        if (!reserve)
            return fail(reserve.status, Reason::risk_or_capital);
        const auto proposal = reserve_proposal(w.modeled.account(), side, {amount}, reserve.value,
                                               in.risk.policy.costs.fee_per_asset);
        if (!proposal)
            return fail(proposal.status, Reason::risk_or_capital);
        if (!admissible_capital(
                evaluate_capital(w.modeled.account(), in.observation.bid, in.observation.ask,
                                 in.broker),
                evaluate_capital(proposal.value, in.observation.bid, in.observation.ask, in.broker),
                true))
            return fail(Status::infeasible, Reason::risk_or_capital);
        while (w.modeled.order(order_id))
            ++order_id;
        const auto before = w.modeled.account().position;
        auto s = w.modeled.submit({order_id, 1, in.risk.budget.identity, side, {amount}, t, 0},
                                  reserve.value, in.risk.policy.costs.fee_per_asset);
        if (s != Status::ok)
            return fail(s, classify(s));
        if (in.pacing && (s = pacer.reserve({amount}, t)) != Status::ok)
            return fail(s, Reason::input);
        std::int64_t fee{};
        if (!checked_mul(amount, in.risk.policy.costs.fee_per_asset.value, fee))
            return fail(Status::overflow, Reason::risk_or_capital);
        while (w.modeled.fill(fill_id))
            ++fill_id;
        s = w.modeled.apply({fill_id++,
                             order_id++,
                             in.risk.budget.identity,
                             {amount},
                             side == Side::buy ? in.observation.ask : in.observation.bid,
                             {fee},
                             filled,
                             filled});
        if (s != Status::ok)
            return fail(s, classify(s));
        Time release{};
        const bool known = release_at(filled, h, release);
        if (known && !push(w, {release, {amount}}))
            return fail(Status::capacity, Reason::bounded_capacity);
        const auto old_used = used;
        used += amount;
        ++out.children;
        out.reserved.value += amount;
        out.remaining.value -= amount;
        if (out.children == 1)
            out.first_submit = t;
        out.last_submit = t;
        out.completion = filled;
        out.idle.value += t.value - started.value;
        out.fill_time.value += latency.value;
        out.readmission_required = true;
        out.model_renewal_required |= filled.value > in.valid_until.value;
        const auto pv = in.pacing ? pacer.view(t) : risk_liquidation::PaceView{};
        const Step step{which,
                        out.children,
                        waits,
                        t,
                        filled,
                        known ? release : Time{},
                        before,
                        {amount},
                        w.modeled.account().position,
                        {old_used},
                        {used},
                        pv.credit_lo,
                        pv.credit_hi,
                        w.modeled.account().cash,
                        w.modeled.account().fees};
        if (all.trace_rows < trace.size())
            trace[all.trace_rows] = step;
        else if (!trace.empty())
            all.trace_truncated = true;
        ++all.trace_rows;
        t = filled;
        if (!add(out.last_submit, cadence, earliest)) {
            if (out.remaining.value)
                return fail(Status::overflow, Reason::time_overflow);
        }
    }
    out.model_renewal_required |= out.completion.value > in.valid_until.value;
    out.final_cash = w.modeled.account().cash;
    out.final_fees = w.modeled.account().fees;
    out.final_financing = w.modeled.account().financing;
    out.status = Status::ok;
    out.reason = Reason::complete;
    return out;
}
} // namespace
Projection project(const Input& in, const Ledger<>& seed, const Assumptions& a, Workspace& w,
                   std::span<Step> trace) noexcept {
    Projection p{};
    p.sequence = in.sequence;
    p.digest = in.digest;
    p.asof = in.now;
    p.valid_until = in.valid_until;
    p.reduction_permission = in.reduction_permission;
    if (in.status != Status::ok) {
        p.status = in.status;
        return p;
    }
    if (&seed == &w.modeled || !a.max_children || a.max_children > order_capacity ||
        in.charges.size() > order_capacity || in.valid_until.value < in.now.value ||
        risk_execution::validate(in.risk) != Status::ok || !in.broker.enabled ||
        in.broker.max_short.value < 0) {
        p.status = Status::invalid;
        return p;
    }
    const auto v =
        risk_execution::inspect(in.risk, seed.account(), in.observation, in.inputs, in.now);
    if (v.status != Status::ok) {
        p.status = v.status;
        return p;
    }
    w.seen = {};
    for (const auto& charge : in.charges) {
        if (w.seen.find(charge.order) || !w.seen.insert(charge.order, 1)) {
            p.status = Status::invalid;
            return p;
        }
        const auto* o = seed.order(charge.order);
        if (!o || (charge.terminal && working(o->state))) {
            p.status = Status::invalid;
            return p;
        }
    }
    bool missing = false;
    seed.for_each_order([&](std::uint64_t id, const OrderRecord& o) {
        if (working(o.state) && !w.seen.find(id))
            missing = true;
    });
    if (missing) {
        p.status = Status::invalid;
        return p;
    }
    if (in.pacing) {
        const auto pv = in.pacer.view(in.now);
        if (pv.status != Status::ok || pv.rate != v.risk.liquidation_capacity ||
            pv.horizon != in.risk.budget.liquidation_horizon) {
            p.status = Status::invalid;
            return p;
        }
    }
    p.status = Status::ok;
    p.reason = Reason::complete;
    const bool has_live = std::any_of(in.charges.begin(), in.charges.end(),
                                      [](const Charge& c) { return !c.terminal; });
    for (unsigned i = 0; i < 4; ++i) {
        if (i == 0 || has_live)
            p.scenarios[i] = simulate(i, in, seed, a, w, p, trace);
        else {
            p.scenarios[i] = p.scenarios[0];
            const auto count = p.scenarios[0].children;
            for (std::uint32_t n = 0; n < count; ++n) {
                if (p.trace_rows < trace.size()) {
                    trace[p.trace_rows] = trace[n];
                    trace[p.trace_rows].scenario = i;
                } else if (!trace.empty())
                    p.trace_truncated = true;
                ++p.trace_rows;
            }
        }
        const auto& scenario = p.scenarios[i];
        if (scenario.status == Status::ok) {
            ++p.completed;
            if (p.scenarios[p.worst].status != Status::ok ||
                scenario.completion.value > p.scenarios[p.worst].completion.value)
                p.worst = i;
        } else if (p.status == Status::ok) {
            p.status = scenario.status;
            p.reason = scenario.reason;
        }
    }
    return p;
}
} // namespace research::liquidation_schedule
