#include "research/risk_path.hpp"
#include <algorithm>
#include <cstdlib>
namespace research::risk_path {
namespace {
__extension__ typedef unsigned __int128 U128;
bool area(Wide& v, std::int64_t amount, std::uint64_t dt) noexcept {
    const U128 before = (U128{v.hi} << 64) | v.lo,
               term = U128{static_cast<std::uint64_t>(amount)} * dt;
    if (amount < 0 || ~U128{} - before < term)
        return false;
    const auto after = before + term;
    v = {static_cast<std::uint64_t>(after), static_cast<std::uint64_t>(after >> 64)};
    return true;
}
bool add_time(Time t, std::uint64_t d, Time& out) noexcept {
    if (d > UINT64_MAX - t.value)
        return false;
    out = {t.value + d};
    return true;
}
Price mid(const Observation& o) noexcept {
    return {o.bid.value + (o.ask.value - o.bid.value) / 2};
}
bool mark(const Account& a, const Observation& o, Money& out) noexcept {
    std::int64_t value{};
    return checked_mul(a.position.value, mid(o).value, value) &&
           checked_add(a.cash.value, value, out.value);
}
struct Later {
    bool operator()(const liquidation_schedule::Release& a,
                    const liquidation_schedule::Release& b) const noexcept {
        return a.at.value > b.at.value;
    }
};
struct Runner {
    const Config& c;
    const liquidation_schedule::Input& base;
    Workspace& w;
    std::span<const Node> nodes;
    std::span<Row> trace;
    Summary s{};
    Observation quote{};
    risk_budget::Inputs inputs{};
    risk_liquidation::Pacer announced{}, venue{};
    Time now{}, due{};
    std::uint64_t pending{}, order_id{1}, fill_id{1};
    Side side{};
    std::size_t next{};
    Quantity used{}, venue_capacity{};
    Money equity{}, peak{};
    risk_execution::View view{};
    risk_execution::Plan plan{};
    Status gate{Status::unavailable};
    Quantity requested{};
    bool push(Time terminal, Quantity q) noexcept {
        Time release{};
        if (!add_time(terminal, base.risk.budget.liquidation_horizon.value, release) ||
            !add_time(release, 1, release))
            return true; // unrepresentable release remains charged
        if (w.release_count == w.releases.size())
            return false;
        w.releases[w.release_count++] = {release, q};
        std::push_heap(w.releases.begin(),
                       w.releases.begin() + static_cast<std::ptrdiff_t>(w.release_count), Later{});
        return true;
    }
    void expire() noexcept {
        while (w.release_count && w.releases[0].at.value <= now.value) {
            std::pop_heap(w.releases.begin(),
                          w.releases.begin() + static_cast<std::ptrdiff_t>(w.release_count),
                          Later{});
            used.value -= w.releases[--w.release_count].quantity.value;
        }
    }
    Time validity() const noexcept {
        auto v = inputs.valid_until;
        for (auto t : {inputs.available, inputs.basis.available, quote.stamp.available}) {
            Time end{};
            if (add_time(t, base.risk.budget.input_ttl.value, end))
                v.value = std::min(v.value, end.value);
        }
        return v;
    }
    void control() noexcept {
        view = risk_execution::inspect(base.risk, w.ledger.account(), quote, inputs, now);
        plan = {};
        requested = {};
        gate = Status::unavailable;
        if (view.status != Status::ok)
            return;
        if (next < nodes.size()) {
            const auto target = risk_shock::candidate(c.calibration, c.policy, c.sign, base.risk,
                                                      w.ledger.account(), quote, inputs, now);
            if (target.status != Status::ok) {
                view.status = target.status;
                return;
            }
            requested = target.requested;
        }
        plan = risk_execution::track(base.risk, w.ledger.account(), requested, quote, inputs, now,
                                     {OperationalState::normal, Status::ok, true, true}, used);
    }
    bool valuation() noexcept {
        if (!mark(w.ledger.account(), quote, equity))
            return false;
        peak.value = std::max(peak.value, equity.value);
        std::int64_t dd{};
        if (!checked_sub(peak.value, equity.value, dd))
            return false;
        s.maximum_drawdown.value = std::max(s.maximum_drawdown.value, dd);
        return true;
    }
    void row(Kind kind, std::uint64_t id = 0) noexcept {
        const auto previous_gate = gate;
        control();
        gate = previous_gate;
        const auto& a = w.ledger.account();
        const auto p = announced.view(now);
        const Row r{kind,
                    now,
                    id ? id : pending,
                    a.position,
                    a.pending_buy,
                    a.pending_sell,
                    requested,
                    plan.target,
                    used,
                    venue_capacity,
                    a.cash,
                    a.fees,
                    equity,
                    s.execution_cost,
                    s.price_pnl,
                    mid(quote),
                    view.status,
                    gate,
                    view.breached,
                    p.credit_lo,
                    p.credit_hi};
        if (s.rows < trace.size())
            trace[s.rows] = r;
        else if (!trace.empty())
            s.trace_truncated = true;
        ++s.rows;
    }
    Summary finish(Status status) noexcept {
        s.status = status;
        s.end = now;
        const auto& a = w.ledger.account();
        s.position = a.position;
        s.pending_buy = a.pending_buy;
        s.pending_sell = a.pending_sell;
        s.cash = a.cash;
        s.fees = a.fees;
        s.final_equity = equity;
        return s;
    }
    bool integrate(Time to) noexcept {
        const auto dt = to.value - now.value;
        const auto& a = w.ledger.account();
        if (!area(s.exposure_area, std::abs(a.position.value), dt))
            return false;
        const auto worst = std::max(std::abs(a.position.value + a.pending_buy.value),
                                    std::abs(a.position.value - a.pending_sell.value));
        const auto actual_excess = std::max<std::int64_t>(0, worst - venue_capacity.value);
        if (actual_excess)
            s.scenario_breach_time.value += dt;
        if (!area(s.scenario_excess_area, actual_excess, dt))
            return false;
        control();
        if (view.status != Status::ok) {
            s.unavailable_time.value += dt;
            return true;
        }
        if (view.breached)
            s.breach_time.value += dt;
        const auto excess =
            std::max({std::int64_t{0}, view.risk.committed_upper.value - view.upper.value,
                      view.lower.value - view.risk.committed_lower.value});
        return area(s.risk_area, view.risk.risk_used.value, dt) && area(s.excess_area, excess, dt);
    }
    Summary execute() noexcept {
        now = base.now;
        quote = base.observation;
        inputs = base.inputs;
        announced = base.pacer;
        venue = risk_liquidation::Pacer({true, {1}}, base.risk.budget.liquidation_horizon);
        venue_capacity = view.risk.liquidation_capacity;
        if (venue.publish(venue_capacity, c.end, now) != Status::ok)
            return finish(Status::invalid);
        s.asof = now;
        s.flatten_from = nodes.back().at;
        if (!valuation())
            return finish(Status::overflow);
        s.initial_equity = equity;
        peak = equity;
        w.release_count = 0;
        used = {};
        for (const auto& charge : base.charges) {
            if (!checked_add(used.value, charge.quantity.value, used.value) ||
                !push(charge.terminal_at, charge.quantity))
                return finish(Status::capacity);
        }
        while (true) {
            const auto before_rows = s.rows;
            expire();
            if (next < nodes.size() && nodes[next].at == now) {
                const auto old = equity;
                const auto& n = nodes[next++];
                quote = n.quote;
                inputs = n.inputs;
                if (!valuation())
                    return finish(Status::overflow);
                std::int64_t move{};
                if (!checked_sub(equity.value, old.value, move) ||
                    !checked_add(s.price_pnl.value, move, s.price_pnl.value))
                    return finish(Status::overflow);
                control();
                const auto until = validity();
                if (view.status == Status::ok) {
                    if (announced.publish(view.risk.liquidation_capacity, until, now) != Status::ok)
                        return finish(Status::invalid);
                } else if (announced.withdraw(now) != Status::ok)
                    return finish(Status::invalid);
                using ledger_detail::SignedWide;
                const auto v = static_cast<SignedWide>(n.venue_volume.value) *
                               base.risk.budget.volume_participation_ppm / risk_budget::ppm;
                if (v > max_policy_quantity)
                    return finish(Status::invalid);
                venue_capacity = {static_cast<std::int64_t>(v)};
                if (venue.publish(venue_capacity, c.end, now) != Status::ok)
                    return finish(Status::invalid);
                row(Kind::node);
            }
            if (pending && due.value <= now.value && venue.view(now).available.value >= 1) {
                const auto old = equity;
                while (w.ledger.fill(fill_id))
                    ++fill_id;
                const auto status = w.ledger.apply({fill_id++,
                                                    pending,
                                                    base.risk.budget.identity,
                                                    {1},
                                                    side == Side::buy ? quote.ask : quote.bid,
                                                    base.risk.policy.costs.fee_per_asset,
                                                    now,
                                                    now});
                if (status != Status::ok)
                    return finish(status);
                if (venue.reserve({1}, now) != Status::ok || !push(now, {1}))
                    return finish(Status::capacity);
                ++s.fills;
                ++s.turnover.value;
                if (!valuation())
                    return finish(Status::overflow);
                std::int64_t cost{};
                if (!checked_sub(old.value, equity.value, cost) ||
                    !checked_add(s.execution_cost.value, cost, s.execution_cost.value))
                    return finish(Status::overflow);
                const auto filled = pending;
                pending = 0;
                row(Kind::fill, filled);
            }
            if (next == nodes.size() && !pending && !w.ledger.account().position.value &&
                !s.flat_completed) {
                s.flat_completed = true;
                s.flat_at = now;
            }
            if (now == c.end) {
                row(Kind::end);
                return finish(Status::ok);
            }
            control();
            if (!pending && plan.status == Status::ok && plan.suggested.value &&
                announced.view(now).available.value >= 1) {
                if (s.orders == c.max_orders)
                    return finish(Status::capacity);
                side = plan.suggested.value > 0 ? Side::buy : Side::sell;
                const auto admission = risk_execution::admit(
                    base.risk, w.ledger.account(), quote, inputs, now,
                    {OperationalState::normal, Status::ok, true, true}, side, {1}, used);
                gate = admission.status;
                const auto reserve = stressed_price(side == Side::buy ? quote.ask : quote.bid,
                                                    base.broker.price_stress_ppm, side);
                if (gate == Status::ok && reserve) {
                    const auto proposal =
                        reserve_proposal(w.ledger.account(), side, {1}, reserve.value,
                                         base.risk.policy.costs.fee_per_asset);
                    if (!proposal)
                        gate = proposal.status;
                    else if (!admissible_capital(evaluate_capital(w.ledger.account(), quote.bid,
                                                                  quote.ask, base.broker),
                                                 evaluate_capital(proposal.value, quote.bid,
                                                                  quote.ask, base.broker),
                                                 admission.reducing))
                        gate = Status::infeasible;
                } else if (gate == Status::ok)
                    gate = reserve.status;
                if (gate == Status::ok) {
                    if (!add_time(now, base.order_latency.value, due))
                        return finish(Status::overflow);
                    while (w.ledger.order(order_id))
                        ++order_id;
                    const auto status =
                        w.ledger.submit({order_id, 1, base.risk.budget.identity, side, {1}, now, 0},
                                        reserve.value, base.risk.policy.costs.fee_per_asset);
                    if (status != Status::ok)
                        return finish(status);
                    if (w.ledger.accept(order_id) != Status::ok ||
                        announced.reserve({1}, now) != Status::ok)
                        return finish(Status::invalid);
                    pending = order_id++;
                    ++used.value;
                    ++s.orders;
                    row(Kind::submit, pending);
                }
            }
            if (s.rows == before_rows)
                row(Kind::clock);
            Time next_time = c.end;
            const auto earlier = [&](Time t) {
                if (t.value > now.value && t.value < next_time.value)
                    next_time = t;
            };
            if (next < nodes.size())
                earlier(nodes[next].at);
            if (pending) {
                Time ready = due.value > now.value ? due : now;
                const auto p = venue.view(ready);
                if (p.status == Status::ok) {
                    if (p.available.value)
                        earlier(ready);
                    else if (p.next_status == Status::ok)
                        earlier(p.next_unit);
                }
            } else {
                if (w.release_count)
                    earlier(w.releases[0].at);
                const auto p = announced.view(now);
                if (p.next_status == Status::ok)
                    earlier(p.next_unit);
            }
            const auto until = validity();
            if (until.value >= now.value && until.value < UINT64_MAX)
                earlier({until.value + 1});
            if (!integrate(next_time))
                return finish(Status::overflow);
            now = next_time;
        }
    }
};
} // namespace
Summary run(const Config& c, const liquidation_schedule::Input& base, const Ledger<>& seed,
            std::span<const Node> nodes, Workspace& w, std::span<Row> trace) noexcept {
    Summary bad{};
    if (base.native_interval.value || base.native_time_overflow ||
        base.native_not_before != base.now) {
        bad.status = Status::unsupported;
        return bad;
    }
    const auto cal = risk_shock::calibrate(c.calibration.reference, c.calibration.sigma,
                                           c.calibration.reference_mid);
    if (!cal || cal.value.monetary_risk != c.calibration.monetary_risk ||
        c.calibration.monetary_risk != base.risk.budget.risk_money ||
        base.inputs.sigma_h != c.calibration.sigma || (c.sign != -1 && c.sign != 1) ||
        c.policy > risk_shock::Policy::liquidity_aware ||
        seed.account().position.value != c.sign * c.calibration.reference.value ||
        seed.account().pending_buy.value || seed.account().pending_sell.value ||
        &seed == &w.ledger || base.status != Status::ok ||
        base.valid_until.value < base.now.value || !base.pacing ||
        base.risk.policy.step.value != 1 || !base.order_latency.value ||
        !valid_capital_config(base.broker) || !base.broker.enabled || !c.max_orders ||
        c.max_orders > 4095 || nodes.empty() || nodes.size() > node_capacity ||
        base.charges.size() > 4096 || nodes.front().at.value <= base.now.value ||
        nodes.back().at.value >= c.end.value)
        return bad;
    auto last = base.now;
    auto quote = base.observation;
    for (const auto& n : nodes) {
        if (n.at.value <= last.value || n.quote.stamp.identity != base.risk.budget.identity ||
            n.quote.stamp.available.value > n.at.value || n.inputs.available.value > n.at.value ||
            n.quote.stamp.available.value < quote.stamp.available.value ||
            n.quote.stamp.sequence < quote.stamp.sequence ||
            (n.quote.stamp.sequence == quote.stamp.sequence && n.quote != quote) ||
            n.quote.bid.value <= 0 || n.quote.ask.value < n.quote.bid.value ||
            n.venue_volume.value < 0)
            return bad;
        last = n.at;
        quote = n.quote;
    }
    const auto initial =
        risk_execution::inspect(base.risk, seed.account(), base.observation, base.inputs, base.now);
    if (initial.status != Status::ok) {
        bad.status = initial.status;
        return bad;
    }
    const auto pace = base.pacer.view(base.now);
    if (pace.status != Status::ok || pace.rate != initial.risk.liquidation_capacity ||
        pace.horizon != base.risk.budget.liquidation_horizon)
        return bad;
    w.seen = {};
    for (const auto& charge : base.charges) {
        const auto* order = seed.order(charge.order);
        if (!order || !charge.terminal || charge.terminal_at.value > base.now.value ||
            charge.quantity != order->request.quantity || charge.quantity.value <= 0 ||
            charge.quantity.value > max_policy_quantity || w.seen.find(charge.order) ||
            !w.seen.insert(charge.order, 1))
            return bad;
    }
    w.ledger = seed;
    Runner runner{c, base, w, nodes, trace};
    runner.view = initial;
    return runner.execute();
}
} // namespace research::risk_path
