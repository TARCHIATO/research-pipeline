#include "research/session.hpp"
#include <algorithm>
namespace research {
risk_execution::Config SessionEngine::risk_configuration() const noexcept {
    auto b = config_.risk_control.budget;
    b.max_short.value = std::min(b.max_short.value, capital_config_.max_short.value);
    b.max_cash_debt.value = std::min(b.max_cash_debt.value, capital_config_.max_cash_debt.value);
    b.initial_margin_ppm = std::max(b.initial_margin_ppm, capital_config_.initial_margin_ppm);
    b.maintenance_margin_ppm =
        std::max(b.maintenance_margin_ppm, capital_config_.maintenance_margin_ppm);
    b.capital_stress_ppm = std::max(b.capital_stress_ppm, capital_config_.price_stress_ppm);
    return {b,
            {config_.target, config_.risk, config_.tracking, config_.quantity_step,
             cost_runtime_.model, config_.decision_policy},
            1};
}
Time SessionEngine::risk_until() const noexcept {
    if (!risk_available_)
        return {};
    auto until = risk_inputs_.valid_until.value;
    const auto bound = [&](Time t) {
        const auto ttl = config_.risk_control.budget.input_ttl.value;
        if (ttl <= UINT64_MAX - t.value)
            until = std::min(until, t.value + ttl);
    };
    bound(risk_inputs_.available);
    bound(risk_inputs_.basis.available);
    return {until};
}
Status SessionEngine::risk_status_at(Time now) const noexcept {
    if (!config_.risk_control.enabled)
        return Status::unsupported;
    if (!market_known_ || !risk_available_)
        return Status::unavailable;
    return risk_execution::inspect(risk_configuration(), ledger_.account(), market_, risk_inputs_,
                                   now)
        .status;
}
Quantity SessionEngine::risk_capacity(Time now, std::uint64_t exclude) const noexcept {
    std::int64_t total{};
    delivery_.for_each([&](std::uint64_t id, const OrderDelivery& d) {
        if (id == exclude || d.risk_charge.value == 0)
            return;
        const bool expired = d.risk_terminal && now.value >= d.risk_terminal_at.value &&
                             now.value - d.risk_terminal_at.value >
                                 config_.risk_control.budget.liquidation_horizon.value;
        if (!expired)
            total += d.risk_charge.value;
    });
    return {total}; // <=4096 * max_policy_quantity
}
Status SessionEngine::receive_risk_update(const Event& e, EventOutcome& out) noexcept {
    if (!config_.risk_control.enabled)
        return Status::unsupported;
    const auto& u = e.risk_update;
    const auto reject = [&](Status s) {
        risk_available_ = false;
        decision_ = {};
        target_policy_ = {};
        cost_policy_ = {};
        native_.status = Status::unavailable;
        native_remaining_ = {};
        cancel_working(out);
        return s;
    };
    if (u.source != config_.risk_control.source || epoch_pending())
        return reject(Status::incompatible);
    if (const auto* old = risk_updates_.find(u.version))
        return *old == u ? Status::duplicate : reject(Status::conflict);
    if (config_.risk_control.history == RiskHistoryPolicy::rolling_window && u.version &&
        u.version <= risk_updates_.view(config_.risk_control.history).forgotten_through)
        return reject(Status::stale);
    if (u.expected_version != risk_version_)
        return reject(Status::conflict);
    if (risk_version_ == UINT64_MAX)
        return reject(Status::overflow);
    if (u.version != risk_version_ + 1)
        return reject(Status::invalid);
    if (u.inputs.available.value > now_.value)
        return reject(Status::future);
    if (risk_version_ && (u.inputs.available.value < risk_inputs_.available.value ||
                          u.inputs.basis.available.value < risk_inputs_.basis.available.value))
        return reject(Status::invalid);
    if (std::none_of(u.provenance.begin(), u.provenance.end(), [](auto b) { return b != 0; }))
        return reject(Status::invalid);
    const auto view =
        risk_execution::inspect(risk_configuration(), ledger_.account(), market_, u.inputs, now_);
    if (!market_known_ || view.status != Status::ok)
        return reject(market_known_ ? view.status : Status::unavailable);
    if (!risk_updates_.insert(u, config_.risk_control.history))
        return reject(Status::capacity);
    risk_inputs_ = u.inputs;
    risk_version_ = u.version;
    risk_provenance_ = u.provenance;
    risk_available_ = true;
    decision_ = {};
    target_policy_ = {};
    cost_policy_ = {};
    native_.status = Status::unavailable;
    native_remaining_ = {};
    cancel_working(out);
    if (decision_forecast_known_ && decision_forecast_.basis == market_.stamp &&
        validate_forecast(decision_forecast_, market_, now_) == Status::ok) {
        const auto status = choose_forecast_decision(decision_forecast_);
        if (config_.published_forecast.enabled)
            forecast_status_ = status;
    }
    return Status::ok;
}
void SessionEngine::risk_pace_sync() noexcept {
    if (!config_.risk_control.pacing.enabled)
        return;
    if (risk_status_at(now_) != Status::ok) {
        (void)risk_pacer_.withdraw(now_);
        return;
    }
    const auto view = risk_execution::inspect(risk_configuration(), ledger_.account(), market_,
                                              risk_inputs_, now_);
    auto until = risk_until();
    const auto ttl = config_.risk_control.budget.input_ttl.value;
    if (ttl <= UINT64_MAX - market_.stamp.available.value)
        until.value = std::min(until.value, market_.stamp.available.value + ttl);
    const auto status = risk_pacer_.publish(view.risk.liquidation_capacity, until, now_);
    if (status != Status::ok)
        risk_fault_ = status;
}
Result<Quantity> SessionEngine::risk_paced(Quantity q, Time now) const noexcept {
    if (!config_.risk_control.pacing.enabled)
        return {q, Status::ok};
    const auto pace = risk_pacer_.view(now);
    if (pace.status != Status::ok)
        return {{}, pace.status};
    const auto magnitude = std::min(q.value < 0 ? -q.value : q.value, pace.available.value);
    return {{q.value < 0 ? -magnitude : magnitude}, Status::ok};
}
Result<Quantity> SessionEngine::risk_suggestion(const Permission& p, Time now) const noexcept {
    const auto status = risk_status_at(now);
    if (status != Status::ok)
        return {{}, status};
    const auto target = drawdown_.breached || capital_.breached ? Quantity{0} : decision_.target;
    const auto plan = risk_execution::track(risk_configuration(), ledger_.account(), target,
                                            market_, risk_inputs_, now, p, risk_capacity(now));
    return plan.status == Status::ok ? risk_paced(plan.suggested, now)
                                     : Result<Quantity>{{}, plan.status};
}
Status SessionEngine::risk_order_status(std::uint64_t id, Time now, Quantity total,
                                        bool keeping) const noexcept {
    const auto status = risk_status_at(now);
    if (status != Status::ok)
        return status;
    const auto* o = ledger_.order(id);
    const auto* d = delivery_.find(id);
    if (!o || !d)
        return Status::unknown_order;
    if (now.value > d->risk_deadline.value)
        return Status::stale;
    auto before = risk_execution::without_reservation(ledger_.account(), *o);
    if (!before)
        return before.status;
    const auto q = Quantity{o->request.quantity.value - o->filled.value};
    auto c = risk_configuration();
    if (keeping)
        c.policy.step = {1};
    auto used = total.value;
    const bool expired = d->risk_terminal && now.value >= d->risk_terminal_at.value &&
                         now.value - d->risk_terminal_at.value > c.budget.liquidation_horizon.value;
    if (!expired)
        used -= d->risk_charge.value;
    const auto admission = risk_execution::admit(c, before.value, market_, risk_inputs_, now,
                                                 permission_at(now), o->request.side, q, {used});
    return admission.status;
}
void SessionEngine::risk_after_fact(const Event& e, Status status) noexcept {
    if (!config_.risk_control.enabled || status != Status::ok)
        return;
    std::uint64_t id{};
    if (e.kind == EventKind::fill)
        id = e.fill.order_id;
    else if (e.kind == EventKind::order_closure)
        id = e.closure.order_id;
    else if (e.kind == EventKind::rejected)
        id = e.reference;
    else if (e.kind == EventKind::fill_correction) {
        const auto* f = ledger_.fill(e.correction.fill_id);
        if (f)
            id = f->original.order_id;
    }
    if (!id)
        return;
    auto* d = delivery_.find(id);
    const auto* o = ledger_.order(id);
    if (!d || !o)
        return;
    if (e.kind == EventKind::fill && d->risk_cancel_ack &&
        e.fill.exchange.value > d->risk_cancel_effective.value)
        risk_fault_ = Status::conflict;
    if (e.kind == EventKind::rejected || e.kind == EventKind::order_closure ||
        o->state == OrderState::filled || d->risk_terminal) {
        d->risk_terminal = true;
        d->risk_terminal_at = now_;
    }
}
void SessionEngine::risk_cancel_orders(EventOutcome& out) noexcept {
    const auto status = risk_status_at(now_);
    const auto used = risk_capacity(now_);
    risk_execution::Plan plan{};
    if (status == Status::ok && decision_.id != 0) {
        const auto target =
            drawdown_.breached || capital_.breached ? Quantity{0} : decision_.target;
        plan = risk_execution::track(risk_configuration(), ledger_.account(), target, market_,
                                     risk_inputs_, now_, permission(), used);
    }
    ledger_.for_each_order([&](std::uint64_t id, const OrderRecord& o) {
        if (o.state != OrderState::submitted && o.state != OrderState::accepted &&
            o.state != OrderState::cancel_pending && o.state != OrderState::reconciliation_required)
            return;
        const auto* d = delivery_.find(id);
        const bool obsolete =
            d && !d->transmitted && !d->venue_confirmed && o.request.decision_id != decision_.id;
        const bool cancel = status != Status::ok || plan.status != Status::ok || obsolete ||
                            (o.request.side == Side::buy ? plan.cancel_buys : plan.cancel_sells) ||
                            used.value > plan.view.risk.liquidation_capacity.value ||
                            risk_order_status(id, now_, used, true) != Status::ok;
        if (cancel) {
            const auto s = request_cancel(id, out);
            if (s != Status::ok && s != Status::duplicate) {
                out.action_status = s;
                risk_fault_ = s;
            }
        }
    });
}
void SessionEngine::risk_export(EventOutcome& out) const noexcept {
    out.risk_status = risk_status_at(now_);
    out.risk_version = risk_version_;
    out.risk_capacity_used = risk_capacity(now_);
    out.risk_valid_until = risk_until();
    out.risk_provenance = risk_provenance_;
    if (out.risk_status == Status::ok && decision_.id) {
        const auto target =
            drawdown_.breached || capital_.breached ? Quantity{0} : decision_.target;
        out.risk_plan =
            risk_execution::track(risk_configuration(), ledger_.account(), target, market_,
                                  risk_inputs_, now_, out.permission, out.risk_capacity_used);
    } else
        out.risk_plan.status = out.risk_status;
    if (config_.risk_control.pacing.enabled) {
        out.risk_pacing = risk_pacer_.view(now_);
        out.risk_pacing.unpaced = out.risk_plan.suggested;
        const auto paced = risk_paced(out.risk_plan.suggested, now_);
        out.risk_pacing.paced = paced ? paced.value : Quantity{};
        out.risk_plan.suggested = out.risk_pacing.paced;
    }
    if (out.risk_status == Status::ok) {
        const auto view = risk_execution::inspect(risk_configuration(), ledger_.account(), market_,
                                                  risk_inputs_, now_);
        out.liquidation = risk_liquidation::forecast(
            view.risk.worst_absolute, view.risk.liquidation_capacity, out.risk_capacity_used,
            config_.risk_control.budget.liquidation_horizon, view.risk.stress_used,
            out.account.pending_buy.value != 0 || out.account.pending_sell.value != 0,
            config_.risk_control.pacing.enabled ? &risk_pacer_ : nullptr, now_);
    } else
        out.liquidation.status = out.risk_status;
}

void SessionEngine::risk_hash(const EventOutcome& out) noexcept {
    hash(risk_version_);
    hash(risk_available_ ? 1 : 0);
    hash(static_cast<std::uint64_t>(out.risk_status));
    hash(out.risk_valid_until.value);
    hash(static_cast<std::uint64_t>(out.risk_capacity_used.value));
    hash(static_cast<std::uint64_t>(out.risk_plan.status));
    hash(static_cast<std::uint64_t>(out.risk_plan.target.value));
    hash(static_cast<std::uint64_t>(out.risk_plan.suggested.value));
    hash(out.risk_plan.view.breached);
    for (auto b : risk_provenance_)
        hash(b);
    if (config_.risk_control.pacing.enabled) {
        const auto& p = out.risk_pacing;
        hash(static_cast<std::uint64_t>(p.status));
        hash(p.initialized ? 1 : 0);
        hash(p.active ? 1 : 0);
        hash(p.clock.value);
        hash(p.valid_until.value);
        hash(static_cast<std::uint64_t>(p.rate.value));
        hash(p.credit_lo);
        hash(p.credit_hi);
        hash(static_cast<std::uint64_t>(p.next_status));
        hash(p.next_unit.value);
        hash(static_cast<std::uint64_t>(out.liquidation.status));
        hash(out.liquidation.steady_duration.value);
        hash(out.liquidation.pacing_delay.value);
    }
    if (config_.risk_control.history == RiskHistoryPolicy::rolling_window) {
        const auto history = risk_updates_.view(config_.risk_control.history);
        hash(static_cast<std::uint64_t>(history.policy));
        hash(history.oldest);
        hash(history.forgotten_through);
        hash(history.retained);
    }
    delivery_.for_each([&](std::uint64_t id, const OrderDelivery& d) {
        hash(id);
        hash(static_cast<std::uint64_t>(d.risk_charge.value));
        hash(d.risk_deadline.value);
        hash(d.risk_terminal ? 1 : 0);
        hash(d.risk_terminal_at.value);
        hash(d.risk_cancel_ack ? 1 : 0);
        hash(d.risk_cancel_effective.value);
    });
}
} // namespace research
