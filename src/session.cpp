#include "research/session.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
namespace research {
SessionEngine::SessionEngine(PipelineConfig c) noexcept
    : config_(c), cost_runtime_(c.cost_runtime),
      risk_pacer_(c.risk_control.pacing, c.risk_control.budget.liquidation_horizon),
      ledger_(c.identity, c.initial_cash), supervisor_(c.supervision),
      drawdown_{c.initial_cash, c.drawdown_limit, false} {
    capital_config_ = c.capital;
    market_identity_ = c.identity;
    Observation probe{{c.identity, 1, {1}, {1}, Quality::valid, true},
                      {100 * money_scale},
                      {100 * money_scale},
                      {100},
                      {100}};
    const bool directional = c.tracking.mode == Mode::directional;
    const bool parent = c.tracking.mode == Mode::parent_execution;
    const auto forecast =
        directional ? forecast_imbalance(probe, {1}, c.forecast) : Result<Forecast>{};
    const auto bound = position_limit(probe, c.risk);
    valid_config_ = c.supervision.degrade_after.value <= c.supervision.expire_after.value &&
                    c.fallback.reducing_hold.value <=
                        c.supervision.expire_after.value - c.supervision.degrade_after.value &&
                    c.quantity_step.value > 0 && c.quantity_step.value <= max_policy_quantity &&
                    c.tracking.max_child.value % c.quantity_step.value == 0 &&
                    c.identity.session != 0 && c.identity.generation != 0 &&
                    c.identity.instrument != 0 && c.initial_cash.value > 0 &&
                    c.fee_per_asset.value >= 0 && c.drawdown_limit.value > 0 &&
                    c.supervision.expire_after.value > 0 &&
                    c.supervision.degrade_after.value <= c.supervision.expire_after.value &&
                    c.tracking.max_child.value > 0 &&
                    c.tracking.max_child.value <= max_policy_quantity && bound &&
                    ((directional && forecast &&
                      robust_target({0}, forecast.value, c.target, c.quantity_step)) ||
                     (parent && c.parent.source != 0 && c.parent.decision_ttl.value > 0 &&
                      c.capital.enabled)) &&
                    valid_capital_config(c.capital) &&
                    (!c.native_control.required ||
                     (c.native_control.source != 0 && c.native_control.ttl.value > 0 &&
                      c.native_control.minimum_interval.value > 0));
    valid_config_ = valid_config_ && valid_closeout(c.closeout, c.order_latency) &&
                    (!c.closeout.enabled || (directional && c.risk_control.enabled &&
                                             c.cost_runtime.enabled && c.native_control.required));
    if (c.published_forecast.enabled) {
        const auto& p = c.published_forecast;
        valid_config_ = valid_config_ && directional &&
                        (c.native_control.required == p.native_enabled) && p.source != 0 &&
                        p.model_version != 0 && p.minimum_support != 0 && p.tick.value > 0 &&
                        p.latency == c.order_latency && p.latency.value > 0 &&
                        std::any_of(p.model_sha256.begin(), p.model_sha256.end(),
                                    [](auto b) { return b != 0; });
    }
    valid_config_ =
        valid_config_ && (!c.published_forecast.native_enabled || c.published_forecast.enabled);
    valid_config_ = valid_config_ && valid_cost_runtime(c.cost_runtime, c.tracking.mode,
                                                        c.forecast.horizon, c.fee_per_asset);
    valid_config_ = valid_config_ && (!c.cost_updates || c.cost_runtime.enabled);
    valid_config_ =
        valid_config_ && valid_decision_policy(c.decision_policy, c.quantity_step) &&
        (default_decision_policy(c.decision_policy) || (directional && c.cost_runtime.enabled));
    valid_config_ = valid_config_ && valid_risk_runtime(c);
    refresh_capital();
}
Result<Time> SessionEngine::next_wakeup() const noexcept {
    Result<Time> result{{}, Status::unavailable};
    const auto consider = [&](Time t) noexcept {
        if (t.value > now_.value && (!result || t.value < result.value.value))
            result = {t, Status::ok};
    };
    const auto expires = [&](Time basis, Duration ttl) noexcept {
        if (basis.value < UINT64_MAX - ttl.value)
            consider({basis.value + ttl.value + 1});
    };
    if (cost_runtime_.enabled) {
        consider(cost_runtime_.available);
        if (cost_runtime_.valid_until.value != UINT64_MAX)
            consider({cost_runtime_.valid_until.value + 1});
    }
    if (config_.risk_control.enabled) {
        const auto until = risk_until();
        if (risk_available_ && until.value != UINT64_MAX)
            consider({until.value + 1});
        delivery_.for_each([&](std::uint64_t, const OrderDelivery& d) {
            if (d.risk_charge.value == 0)
                return;
            if (d.risk_deadline.value != UINT64_MAX)
                consider({d.risk_deadline.value + 1});
            if (d.risk_terminal)
                expires(d.risk_terminal_at, config_.risk_control.budget.liquidation_horizon);
        });
    }
    if (config_.risk_control.pacing.enabled) {
        const auto paced = risk_pacer_.view(now_);
        if (paced.status == Status::ok && paced.next_status == Status::ok)
            consider(paced.next_unit);
    }
    if (config_.closeout.enabled) {
        consider(config_.closeout.begin);
        consider(config_.closeout.deadline);
        const auto last = closeout_handoff_deadline(config_.closeout, config_.order_latency);
        if (last && last.value.value < UINT64_MAX)
            consider({last.value.value + 1});
    }
    const auto quote = supervisor_.next_wakeup(now_);
    if (quote)
        consider(quote.value);
    if (decision_.id != 0 && decision_.status == Status::ok)
        expires(decision_.created, decision_ttl());
    if (config_.native_control.required && native_.status == Status::ok &&
        native_.valid_until.value != UINT64_MAX)
        consider({native_.valid_until.value + 1});
    if (config_.fallback.reducing_hold.value != 0 && market_known_ &&
        config_.supervision.degrade_after.value <=
            UINT64_MAX - config_.fallback.reducing_hold.value)
        expires(market_.stamp.available,
                {config_.supervision.degrade_after.value + config_.fallback.reducing_hold.value});
    const auto p = parents_.active();
    if (config_.tracking.mode == Mode::parent_execution && p.phase == ParentPhase::active)
        consider(p.mandate.deadline); // parent expires at >=, unlike freshness
    return result;
}
Status SessionEngine::transmission_status(std::uint64_t id, Time now) const noexcept {
    const auto* o = ledger_.order(id);
    const auto* d = delivery_.find(id);
    if (!o || !d)
        return Status::unknown_order;
    if (now.value < now_.value)
        return Status::future;
    if (o->state != OrderState::submitted || o->filled.value != 0 || d->transmitted ||
        d->venue_confirmed || d->active_cancel != 0)
        return Status::wrong_state;
    if (!market_known_ || epoch_pending() || risk_fault_ != Status::ok)
        return Status::unavailable;
    if (cost_runtime_.enabled && cost_runtime_status(cost_runtime_, now) != Status::ok)
        return cost_runtime_status(cost_runtime_, now);
    if (o->request.decision_id != decision_.id || decision_.status != Status::ok ||
        decision_.basis != market_.stamp || now.value < decision_.created.value ||
        now.value - decision_.created.value > decision_ttl().value)
        return Status::stale;
    if (now.value < market_.stamp.available.value ||
        now.value - market_.stamp.available.value > config_.supervision.expire_after.value)
        return Status::stale;
    if (config_.native_control.required &&
        (native_.status != Status::ok || native_.decision_id != decision_.id ||
         now.value > native_.valid_until.value))
        return Status::stale;
    if (config_.tracking.mode == Mode::parent_execution &&
        (parents_.active().phase != ParentPhase::active ||
         now.value >= parents_.active().mandate.deadline.value))
        return Status::stale;
    if (!capital_.enabled || capital_.status != Status::ok || o->reserve_price.value <= 0)
        return Status::unavailable;
    if ((o->request.side == Side::buy && o->reserve_price.value < market_.ask.value) ||
        (o->request.side == Side::sell && o->reserve_price.value > market_.bid.value))
        return Status::stale;
    const auto deadline = transmission_deadline(id);
    if (!deadline || now.value > deadline.value.value)
        return Status::stale;
    const auto p = permission_at(now);
    const auto& a = ledger_.account();
    const auto bound = position_limit(market_, config_.risk);
    std::int64_t high{}, low{};
    if (!bound || !checked_add(a.position.value, a.pending_buy.value, high) ||
        !checked_sub(a.position.value, a.pending_sell.value, low))
        return Status::overflow;
    if (config_.risk_control.enabled) {
        const auto status = risk_order_status(id, now, risk_capacity(now));
        if (status != Status::ok)
            return status;
    }
    if (p.may_increase &&
        now.value - market_.stamp.available.value <= config_.supervision.degrade_after.value &&
        !capital_.breached && capital_.initial_gap.value == 0 && high <= bound.value.value &&
        low >= -bound.value.value)
        return Status::ok;
    return p.may_reduce && aggregate_reduction(a, o->request.side) ? Status::ok
                                                                   : Status::infeasible;
}
Result<Time> SessionEngine::transmission_deadline(std::uint64_t id) const noexcept {
    if (!valid_config_)
        return {{}, Status::invalid};
    if (!ledger_.order(id) || !market_known_ || decision_.id == 0)
        return {{}, Status::unavailable};
    std::uint64_t until = UINT64_MAX;
    const auto bound = [&](Time base, Duration ttl) noexcept {
        if (ttl.value <= UINT64_MAX - base.value)
            until = std::min(until, base.value + ttl.value);
    };
    auto quote_ttl = config_.supervision.degrade_after;
    const auto* order = ledger_.order(id);
    if (config_.fallback.reducing_hold.value != 0 && order->request.decision_id == decision_.id &&
        aggregate_reduction(ledger_.account(), order->request.side))
        quote_ttl.value += config_.fallback.reducing_hold.value;
    bound(market_.stamp.available, quote_ttl);
    bound(decision_.created, decision_ttl());
    if (cost_runtime_.enabled)
        until = std::min(until, cost_runtime_.valid_until.value);
    if (config_.native_control.required)
        until = std::min(until, native_.valid_until.value);
    if (config_.tracking.mode == Mode::parent_execution) {
        const auto end = parents_.active().mandate.deadline.value;
        if (end == 0)
            return {{}, Status::stale};
        until = std::min(until, end - 1);
    }
    if (config_.risk_control.enabled) {
        until = std::min(until, risk_until().value);
        const auto* d = delivery_.find(id);
        if (d && d->risk_charge.value > 0)
            until = std::min(until, d->risk_deadline.value);
    }
    if (closeout_active(config_.closeout, now_)) {
        const auto last = closeout_handoff_deadline(config_.closeout, config_.order_latency);
        if (!last)
            return {{}, last.status};
        until = std::min(until, last.value.value);
    }
    return {{until}, Status::ok};
}
Status SessionEngine::choose_forecast_decision(const Forecast& f) noexcept {
    if (config_.risk_control.enabled && validate_forecast(f, market_, now_) == Status::ok) {
        decision_forecast_ = f;
        decision_forecast_known_ = true;
    }
    cost_policy_ = {};
    if (cost_runtime_.enabled) {
        const auto status = cost_runtime_status(cost_runtime_, now_);
        if (status != Status::ok) {
            cost_policy_ = {};
            target_policy_ = {};
            target_policy_.status = status;
            target_policy_.reason =
                status == Status::future ? TargetReason::future_input : TargetReason::expired;
            return status;
        }
        auto effective = f;
        effective.valid_until.value =
            std::min(effective.valid_until.value, cost_runtime_.valid_until.value);
        if (config_.risk_control.enabled) {
            effective.valid_until.value = std::min(effective.valid_until.value, risk_until().value);
            const auto risk_ready = risk_status_at(now_);
            if (risk_ready != Status::ok) {
                target_policy_ = {};
                target_policy_.status = risk_ready;
                return risk_ready;
            }
            auto plan = risk_execution::choose(
                risk_configuration(), ledger_.account(), effective, market_, risk_inputs_, now_,
                {OperationalState::normal, Status::ok, true, true}, risk_capacity(now_));
            cost_policy_ = plan.base;
            target_policy_ = plan.base.policy;
            if (plan.status != Status::ok || plan.fallback) {
                target_policy_.status =
                    plan.status == Status::ok ? Status::infeasible : plan.status;
                return target_policy_.status;
            }
            target_policy_.target = target_policy_.candidate = plan.target;
            target_policy_.lower = plan.lower;
            target_policy_.upper = plan.upper;
            target_policy_.objective = plan.objective;
            target_policy_.status = Status::ok;
            target_policy_.active_constraints = target_policy_.curvature == 0 ? 64U : 0U;
            if (plan.target == plan.lower)
                target_policy_.active_constraints |= 1U;
            if (plan.target == plan.upper)
                target_policy_.active_constraints |= 2U;
            target_policy_.reason = plan.target == ledger_.account().position
                                        ? TargetReason::discrete_hold
                                        : TargetReason::trade;
        } else {
            cost_policy_ = cost_decision(ledger_.account(), effective, market_, now_,
                                         {OperationalState::normal, Status::ok, true, true},
                                         {config_.target, config_.risk, config_.tracking,
                                          config_.quantity_step, cost_runtime_.model,
                                          config_.decision_policy});
            target_policy_ = cost_policy_.policy;
        }
        if (!config_.risk_control.enabled && cost_policy_.status != Status::ok)
            return cost_policy_.status;
    } else {
        target_policy_ = publish_target(
            ledger_.account().position, f, market_, now_,
            {config_.target, config_.risk, config_.quantity_step, config_.fee_per_asset});
    }
    if (target_policy_.status != Status::ok)
        return target_policy_.status;
    if (decision_counter_ == std::numeric_limits<std::uint64_t>::max()) {
        target_policy_.status = Status::overflow;
        target_policy_.reason = TargetReason::numeric_failure;
        return Status::overflow;
    }
    if (drawdown_.breached) {
        target_policy_.target = {0};
        target_policy_.reason = TargetReason::drawdown_override;
        target_policy_.active_constraints |= static_cast<std::uint32_t>(TargetConstraint::drawdown);
    }
    if (closeout_active(config_.closeout, now_)) {
        target_policy_.target = {0};
        target_policy_.reason = TargetReason::scheduled_closeout_override;
        target_policy_.active_constraints |=
            static_cast<std::uint32_t>(TargetConstraint::scheduled_closeout);
        target_policy_.valid_until.value =
            std::min(target_policy_.valid_until.value, config_.closeout.deadline.value);
    }
    decision_ = {++decision_counter_, market_.stamp, now_, target_policy_.target, Status::ok};
    target_policy_.decision_id = decision_.id;
    if (cost_runtime_.enabled)
        cost_policy_.policy.decision_id = decision_.id;
    return Status::ok;
}
Status SessionEngine::receive_cost_update(const Event& e, EventOutcome& out) noexcept {
    const auto& u = e.cost_update;
    if (!config_.cost_updates || !cost_runtime_.enabled)
        return Status::unsupported;
    if (u.source != cost_runtime_.source || u.identity != market_identity_ || epoch_pending())
        return Status::incompatible;
    if (const auto* old = cost_updates_.find(u.version))
        return *old == u ? Status::duplicate : Status::conflict;
    if (u.expected_version != cost_runtime_.version)
        return Status::conflict;
    if (u.expected_version == UINT64_MAX)
        return Status::overflow;
    if (u.version != u.expected_version + 1)
        return Status::invalid;
    if (u.observed_through.value > u.available.value || u.available.value > now_.value)
        return Status::future;
    if (u.valid_until.value < now_.value)
        return Status::stale;
    if (u.available.value < cost_runtime_.available.value ||
        u.observed_through.value < cost_observed_through_.value ||
        u.horizon != config_.cost_runtime.horizon ||
        std::none_of(u.provenance.begin(), u.provenance.end(), [](auto b) { return b != 0; }))
        return Status::invalid;
    const CostRuntimeConfig next{true,          u.source,  u.version, u.available,
                                 u.valid_until, u.horizon, u.model};
    if (!valid_cost_runtime(next, config_.tracking.mode, config_.forecast.horizon,
                            config_.fee_per_asset))
        return Status::invalid;
    if (!cost_updates_.insert(u.version, u))
        return Status::capacity;
    cost_runtime_ = next;
    cost_observed_through_ = u.observed_through;
    cost_provenance_ = u.provenance;
    cost_update_sequence_ = e.sequence;
    if (config_.risk_control.enabled)
        decision_forecast_known_ = false;
    // Replacements withdraw every old intent. Reservations remain ledger facts.
    decision_ = {};
    target_policy_ = {};
    cost_policy_ = {};
    published_ = {};
    forecast_status_ = Status::unavailable;
    native_.status = Status::unavailable;
    native_remaining_ = {};
    cancel_working(out);
    return Status::ok;
}
Status SessionEngine::receive_forecast(const Event& e) noexcept {
    if (config_.risk_control.enabled)
        decision_forecast_known_ = false;
    if (!config_.published_forecast.enabled)
        return Status::unsupported;
    cost_policy_ = {};
    target_policy_ = {};
    decision_ = {}; // no failed replacement can leave an older target usable
    published_ = {};
    forecast_status_ = Status::unavailable;
    const auto& f = e.forecast;
    const auto& c = config_.published_forecast;
    const auto fail = [&](Status s) {
        forecast_status_ = s;
        target_policy_.status = s;
        target_policy_.reason = s == Status::stale         ? TargetReason::expired
                                : s == Status::future      ? TargetReason::future_input
                                : s == Status::unavailable ? TargetReason::unavailable
                                : s == Status::overflow    ? TargetReason::numeric_failure
                                                           : TargetReason::invalid_input;
        return s;
    };
    if (!market_known_ || epoch_pending() || f.source != c.source ||
        f.model_sha256 != c.model_sha256 || f.model_version != c.model_version ||
        f.based_on_event != market_event_sequence_ || f.basis != market_.stamp ||
        f.latency != c.latency || f.horizon != config_.forecast.horizon ||
        market_.bid.value % c.tick.value != 0 || market_.ask.value % c.tick.value != 0)
        return fail(Status::incompatible);
    if (cost_update_sequence_ != 0 && market_event_sequence_ <= cost_update_sequence_)
        return fail(Status::stale);
    if (forecast_market_event_ == market_event_sequence_)
        return fail(Status::duplicate); // one publication attempt per accepted observation
    forecast_market_event_ = market_event_sequence_;
    if (f.available != now_ || now_.value < market_.stamp.available.value ||
        now_.value < c.model_available.value)
        return fail(Status::future);
    const auto until = advance(market_.stamp.available, config_.forecast.ttl);
    if (!until || f.valid_until.value < now_.value || f.valid_until.value > until.value.value)
        return fail(Status::stale);
    if (!std::isfinite(f.mean) || !std::isfinite(f.residual_second_moment) ||
        f.residual_second_moment < 0 || !std::isfinite(f.q10) || !std::isfinite(f.q50) ||
        !std::isfinite(f.q90) || f.q10 > f.q50 || f.q50 > f.q90)
        return fail(Status::invalid);
    if (f.origin == ForecastOrigin::absent) {
        if (f.reason == Status::ok || f.valid_until != now_ || f.mean != 0 ||
            f.residual_second_moment != 0 || f.support != 0 || f.q10 != 0 || f.q50 != 0 ||
            f.q90 != 0 || f.pooled)
            return fail(Status::invalid);
        published_ = f;
        return fail(f.reason);
    }
    if (f.origin == ForecastOrigin::learned) {
        if (f.reason != Status::ok || f.support < c.minimum_support)
            return fail(Status::unavailable);
    } else if (f.origin == ForecastOrigin::zero_reference) {
        if (!c.allow_zero_reference || f.reason != Status::unavailable || f.mean != 0 ||
            f.residual_second_moment != config_.forecast.variance || f.support != 0 || f.q10 != 0 ||
            f.q50 != 0 || f.q90 != 0 || f.pooled)
            return fail(Status::invalid);
    } else
        return fail(Status::invalid);
    const Forecast forecast{f.basis,
                            f.available,
                            f.valid_until,
                            f.horizon,
                            f.mean,
                            f.residual_second_moment,
                            config_.forecast.ambiguity,
                            f.model_version};
    published_ = f;
    const auto status = choose_forecast_decision(forecast);
    forecast_status_ = status;
    return status;
}
Status SessionEngine::envelope_status(const Event& e) const noexcept {
    if (!valid_config_)
        return Status::invalid;
    const auto wire = encode_event(e);
    if (!wire)
        return wire.status;
    if (e.sequence == 0)
        return Status::invalid;
    if (e.sequence == sequence_) {
        if (wire.value.size == last_wire_.size &&
            std::equal(wire.value.view().begin(), wire.value.view().end(),
                       last_wire_.view().begin()))
            return Status::duplicate;
        return Status::conflict;
    }
    if (sequence_ == std::numeric_limits<std::uint64_t>::max() || e.sequence != sequence_ + 1)
        return Status::gap;
    if (e.available.value < now_.value)
        return Status::invalid;
    return Status::ok;
}
Permission SessionEngine::permission() noexcept {
    (void)supervisor_.check(now_);
    return permission_at(now_);
}
Permission SessionEngine::permission_at(Time now) const noexcept {
    auto p = supervisor_.inspect(now);
    if (config_.risk_control.enabled) {
        const auto status = risk_status_at(now);
        if (status != Status::ok)
            return {OperationalState::suspended, status, false, false};
    }
    if (cost_update_sequence_ != 0 && market_event_sequence_ <= cost_update_sequence_)
        return {OperationalState::suspended, Status::unavailable, false, false};
    if (cost_runtime_.enabled && cost_runtime_status(cost_runtime_, now) != Status::ok)
        return {OperationalState::suspended, cost_runtime_status(cost_runtime_, now), false, false};
    if (cost_runtime_.enabled &&
        (decision_.id == 0 || decision_.status != Status::ok ||
         (config_.tracking.mode == Mode::directional && target_policy_.status != Status::ok) ||
         (config_.tracking.mode == Mode::parent_execution && parent_cost_.status != Status::ok)))
        return {OperationalState::suspended, Status::unavailable, false, false};
    if (!valid_config_ || now.value < now_.value)
        return {OperationalState::suspended, Status::invalid, false, false};
    if (config_.published_forecast.enabled &&
        (decision_.id == 0 || decision_.status != Status::ok || decision_.basis != market_.stamp ||
         forecast_status_ != Status::ok || now.value > published_.valid_until.value))
        return {OperationalState::suspended, Status::unavailable, false, false};
    if (epoch_pending())
        return {OperationalState::recovering, Status::unavailable, false, false};
    if (capital_.enabled && capital_.status != Status::ok)
        return {OperationalState::suspended, capital_.status, false, false};
    if (config_.tracking.mode == Mode::parent_execution) {
        const auto parent = parents_.active();
        if (parent.phase != ParentPhase::active || now.value >= parent.mandate.deadline.value)
            return {OperationalState::suspended,
                    parent.stop == ParentStop::deadline ? Status::stale : Status::wrong_state,
                    false, false};
    }
    if (config_.native_control.required &&
        (native_.status != Status::ok || now.value > native_.valid_until.value))
        return {OperationalState::suspended,
                native_.status == Status::ok ? Status::stale : native_.status, false, false};
    if (decision_.id != 0 && now.value >= decision_.created.value &&
        now.value - decision_.created.value > decision_ttl().value &&
        (p.may_increase || p.may_reduce))
        return {OperationalState::suspended, Status::stale, false, false};
    if (unresolved_cancels_ != 0 && p.may_increase) {
        p.state = OperationalState::recovering;
        p.reason = Status::unavailable;
        p.may_increase = false;
    }
    if (risk_fault_ != Status::ok)
        return {OperationalState::suspended, risk_fault_, false, false};
    if (drawdown_.breached) {
        p.may_increase = false;
        if (p.may_reduce)
            p.state = OperationalState::reduce_only;
    }
    if (config_.risk_control.enabled &&
        risk_execution::inspect(risk_configuration(), ledger_.account(), market_, risk_inputs_, now)
                .breached != 0) {
        p.may_increase = false;
        if (p.may_reduce) {
            p.state = OperationalState::reduce_only;
            p.reason = Status::infeasible;
        }
    }
    if (capital_.enabled && (capital_.breached || capital_.initial_gap.value > 0)) {
        p.may_increase = false;
        if (p.may_reduce) {
            p.state = OperationalState::reduce_only;
            p.reason = Status::infeasible;
        }
    }
    if (closeout_active(config_.closeout, now)) {
        p.may_increase = false;
        if (now.value >= config_.closeout.deadline.value) {
            p.may_reduce = false;
            p.state = OperationalState::suspended;
            p.reason = Status::stale;
        } else if (p.may_reduce)
            p.state = OperationalState::reduce_only;
    }
    return p;
}
bool SessionEngine::hold_reductions_at(Time now) const noexcept {
    if (!valid_config_ || config_.fallback.reducing_hold.value == 0 || !market_known_ ||
        decision_.id == 0 || decision_.status != Status::ok ||
        now.value < market_.stamp.available.value || !permission_at(now).may_reduce)
        return false;
    const auto age = now.value - market_.stamp.available.value;
    return age > config_.supervision.degrade_after.value &&
           age <= config_.supervision.degrade_after.value + config_.fallback.reducing_hold.value;
}
SafetyState SessionEngine::safety(Time now) const noexcept {
    SafetyState s{};
    s.evaluated = now;
    s.permission = permission_at(now);
    s.exposure = exposure_envelope(ledger_.account());
    s.quote_known = market_known_;
    s.drawdown_latched = drawdown_.breached;
    s.hold_reductions = hold_reductions_at(now);
    const auto cause = [&](SafetyCause c) { s.causes |= static_cast<std::uint32_t>(c); };
    if (!valid_config_)
        cause(SafetyCause::configuration);
    if (now.value < now_.value)
        cause(SafetyCause::clock);
    if (!market_known_ || now.value < market_.stamp.available.value ||
        now.value - market_.stamp.available.value > config_.supervision.degrade_after.value)
        cause(SafetyCause::quote);
    if (decision_.id == 0 || decision_.status != Status::ok || decision_.basis != market_.stamp ||
        now.value < decision_.created.value ||
        now.value - decision_.created.value > decision_ttl().value)
        cause(SafetyCause::target);
    if (config_.native_control.required &&
        (native_.status != Status::ok || now.value > native_.valid_until.value))
        cause(SafetyCause::native);
    if (risk_fault_ != Status::ok || s.exposure.status != Status::ok)
        cause(SafetyCause::accounting);
    if (epoch_pending())
        cause(SafetyCause::epoch);
    if (config_.tracking.mode == Mode::parent_execution &&
        (parents_.active().phase != ParentPhase::active ||
         now.value >= parents_.active().mandate.deadline.value))
        cause(SafetyCause::parent);
    if (capital_.enabled &&
        (capital_.status != Status::ok || capital_.breached || capital_.initial_gap.value != 0))
        cause(SafetyCause::capital);
    if (drawdown_.breached)
        cause(SafetyCause::drawdown);
    if (unresolved_cancels_ != 0)
        cause(SafetyCause::cancellation);
    const auto until = [](Time base, Duration ttl) {
        return Time{ttl.value > UINT64_MAX - base.value ? UINT64_MAX : base.value + ttl.value};
    };
    if (market_known_) {
        s.quote_age = {now.value >= market_.stamp.available.value
                           ? now.value - market_.stamp.available.value
                           : 0};
        s.soft_until = until(market_.stamp.available, config_.supervision.degrade_after);
        const auto grace = valid_config_ ? config_.fallback.reducing_hold.value : 0;
        s.hold_until =
            until(market_.stamp.available, {config_.supervision.degrade_after.value + grace});
        s.dependency_until = until(market_.stamp.available, config_.supervision.expire_after);
        if (decision_.id != 0)
            s.dependency_until.value =
                std::min(s.dependency_until.value, until(decision_.created, decision_ttl()).value);
        if (config_.native_control.required)
            s.dependency_until.value =
                std::min(s.dependency_until.value, native_.valid_until.value);
        if (config_.tracking.mode == Mode::parent_execution) {
            const auto end = parents_.active().mandate.deadline.value;
            s.dependency_until.value = std::min(s.dependency_until.value, end == 0 ? 0 : end - 1);
        }
        s.hold_until.value = std::min(s.hold_until.value, s.dependency_until.value);
    }
    if (config_.risk_control.enabled)
        s.dependency_until.value = std::min(s.dependency_until.value, risk_until().value);
    return s;
}
void SessionEngine::refresh_parent_cost() noexcept {
    if (!cost_runtime_.enabled || config_.tracking.mode != Mode::parent_execution) {
        parent_cost_ = {};
        return;
    }
    if (!market_known_) {
        parent_cost_ = {};
        parent_cost_.status = Status::unavailable;
        return;
    }
    parent_cost_ =
        project_parent_costs(parents_.active(), ledger_.account(), market_, now_, cost_runtime_);
}
void SessionEngine::refresh_capital() noexcept {
    if (!capital_config_.enabled) {
        capital_ = {};
        return;
    }
    if (!market_known_) {
        capital_ = {};
        capital_.enabled = true;
        capital_.status = Status::unavailable;
        capital_.reason = CapitalReason::unavailable;
        return;
    }
    const auto exposure = risk_account();
    if (!exposure) {
        capital_ = {true, true, exposure.status, CapitalReason::numeric};
        return;
    }
    capital_ = evaluate_capital(exposure.value, market_.bid, market_.ask, capital_config_);
}
Result<Quantity> SessionEngine::suggestion(const Permission& p) noexcept {
    if (!market_known_ || decision_.id == 0)
        return {{}, Status::unavailable};
    const auto bound = position_limit(market_, config_.risk);
    if (!bound)
        return {{}, bound.status};
    const auto exposure = risk_account();
    if (!exposure)
        return {{}, exposure.status};
    Result<Quantity> delta{};
    if (config_.tracking.mode == Mode::parent_execution) {
        const auto parent = parents_.active();
        if (parent.phase != ParentPhase::active || (!p.may_increase && !p.may_reduce))
            return {{0}, Status::ok};
        auto maximum = std::min(config_.tracking.max_child.value, parent.available.value);
        const auto side = parent.mandate.side;
        if (side == Side::sell && !parent.mandate.allow_short)
            maximum =
                std::min(maximum, std::max<std::int64_t>(0, exposure.value.position.value -
                                                                exposure.value.pending_sell.value));
        std::int64_t lo = 0, hi = maximum / config_.quantity_step.value;
        while (lo < hi) {
            const auto q = lo + (hi - lo + 1) / 2;
            if (admissible_order(exposure.value, side, {q * config_.quantity_step.value},
                                 bound.value, !p.may_increase))
                lo = q;
            else
                hi = q - 1;
        }
        delta = {{(side == Side::buy ? lo : -lo) * config_.quantity_step.value}, Status::ok};
    } else if (config_.risk_control.enabled) {
        delta = risk_suggestion(p, now_);
    } else {
        const auto target =
            (drawdown_.breached || capital_.breached) ? Quantity{0} : decision_.target;
        if (cost_runtime_.enabled) {
            const auto action = commitment_action(target, ledger_.account(), bound.value, p,
                                                  config_.tracking, config_.quantity_step);
            delta = {action.delta, action.status};
        } else
            delta = tracking_delta(target, ledger_.account(), bound.value, p, config_.tracking,
                                   config_.quantity_step);
    }
    if (!delta || delta.value.value == 0)
        return delta;
    auto limited = delta;
    if (config_.native_control.required) {
        if ((limited.value.value > 0 && native_remaining_.value <= 0) ||
            (limited.value.value < 0 && native_remaining_.value >= 0))
            return {{0}, Status::ok};
        limited.value.value = limited.value.value > 0
                                  ? std::min(limited.value.value, native_remaining_.value)
                                  : std::max(limited.value.value, native_remaining_.value);
    }
    if (!capital_config_.enabled)
        return limited;
    const auto side = limited.value.value > 0 ? Side::buy : Side::sell;
    const auto price = stressed_price(side == Side::buy ? market_.ask : market_.bid,
                                      capital_config_.price_stress_ppm, side);
    if (!price)
        return {{}, price.status};
    const auto magnitude = limited.value.value > 0 ? limited.value.value : -limited.value.value;
    const bool reducing = !p.may_increase;
    std::int64_t lo = 0, hi = magnitude / config_.quantity_step.value;
    while (lo < hi) {
        const auto q = lo + (hi - lo + 1) / 2;
        const auto candidate =
            reserve_proposal(exposure.value, side, {q * config_.quantity_step.value}, price.value,
                             config_.fee_per_asset);
        const auto cap =
            candidate ? evaluate_capital(candidate.value, market_.bid, market_.ask, capital_config_)
                      : CapitalState{true, true, candidate.status, CapitalReason::numeric};
        if (candidate && admissible_capital(capital_, cap, reducing))
            lo = q;
        else
            hi = q - 1;
    }
    return {{(side == Side::buy ? lo : -lo) * config_.quantity_step.value}, Status::ok};
}
Status SessionEngine::choose_parent_decision() noexcept {
    cost_policy_ = {};
    target_policy_ = {};
    decision_ = {};
    const auto parent = parents_.active();
    if (!market_known_ || parent.phase != ParentPhase::active ||
        (cost_update_sequence_ != 0 && market_event_sequence_ <= cost_update_sequence_))
        return Status::ok;
    std::int64_t target{};
    const auto delta =
        parent.mandate.side == Side::buy ? parent.remaining.value : -parent.remaining.value;
    if (!checked_add(ledger_.account().position.value, delta, target) ||
        decision_counter_ == UINT64_MAX)
        return Status::overflow;
    decision_ = {++decision_counter_, market_.stamp, now_, {target}, Status::ok, parent.mandate.id};
    return Status::ok;
}
void SessionEngine::sync_parent_child(std::uint64_t id, EventOutcome& out, std::int64_t timed_delta,
                                      Time exchange) noexcept {
    if (config_.tracking.mode != Mode::parent_execution)
        return;
    const auto* order = ledger_.order(id);
    if (!order || order->request.parent_id == 0)
        return;
    const auto status = parents_.refresh(*order, timed_delta, exchange);
    if (status != Status::ok) {
        risk_fault_ = status;
        out.action_status = status;
    }
}
void SessionEngine::confirm_order(std::uint64_t id) noexcept {
    auto* d = delivery_.find(id);
    if (d && !d->venue_confirmed) {
        --unconfirmed_orders_;
        d->venue_confirmed = true;
    }
}
Status SessionEngine::request_cancel(std::uint64_t order_id, EventOutcome& out) noexcept {
    auto* d = delivery_.find(order_id);
    if (!d)
        return Status::unknown_order;
    if (config_.risk_control.enabled && d->risk_cancel_ack)
        return Status::duplicate;
    if (d->active_cancel != 0) {
        out.cancel_id = d->active_cancel;
        return Status::duplicate;
    }
    if (!cancels_.has_room() || cancel_counter_ == std::numeric_limits<std::uint64_t>::max()) {
        risk_fault_ = Status::capacity;
        return Status::capacity;
    }
    const auto status = ledger_.request_cancel(order_id);
    if (status != Status::ok)
        return status;
    const auto id = ++cancel_counter_;
    if (!cancels_.insert(id, {id, order_id, now_, {}, CancelState::requested, false}))
        return Status::capacity;
    d->active_cancel = id;
    ++unresolved_cancels_;
    ++out.generated_cancels;
    out.cancel_id = id;
    return Status::ok;
}
void SessionEngine::cancel_working(EventOutcome& out, bool increasing_only,
                                   bool current_decision) noexcept {
    ledger_.for_each_order([&](std::uint64_t id, const OrderRecord& order) noexcept {
        if (order.state == OrderState::submitted || order.state == OrderState::accepted ||
            order.state == OrderState::cancel_pending ||
            order.state == OrderState::reconciliation_required) {
            if (increasing_only && aggregate_reduction(ledger_.account(), order.request.side) &&
                (!current_decision || order.request.decision_id == decision_.id))
                return;
            const auto s = request_cancel(id, out);
            if (s != Status::ok && s != Status::duplicate) {
                out.action_status = s;
                risk_fault_ = s;
            }
        }
    });
}
Status SessionEngine::process(const Event& e, EventOutcome& out) noexcept {
    switch (e.kind) {
    case EventKind::epoch_begin: {
        const auto& r = e.epoch;
        if (config_.epoch_source == 0 || config_.accounting.reconciliation_source == 0)
            return Status::unsupported;
        if (r.id == 0 || r.source != config_.epoch_source || r.account != config_.identity)
            return Status::incompatible;
        if (const auto* old = epochs_.find(r.id))
            return old->request == r ? Status::duplicate : Status::conflict;
        if (r.previous != market_identity_ || r.next.session == 0 ||
            r.next.generation <= r.previous.generation ||
            r.next.instrument != config_.identity.instrument ||
            r.supersedes != (epoch_pending() ? epoch_id_ : 0))
            return Status::incompatible;
        if (!epochs_.insert(r.id, {r, EpochPhase::pending, e.sequence, 0}))
            return Status::capacity;
        if (auto* old = epochs_.find(epoch_id_); old && old->phase == EpochPhase::pending)
            old->phase = EpochPhase::superseded;
        epoch_id_ = r.id;
        market_identity_ = r.next;
        supervisor_.authorize_identity(r.next);
        market_known_ = false;
        market_ = {};
        published_ = {};
        forecast_status_ = Status::unavailable;
        cost_policy_ = {};
        target_policy_ = {};
        decision_ = {};
        native_.status = Status::unavailable;
        native_remaining_ = {};
        recovery_fence_sequence_ = e.sequence;
        return Status::ok;
    }
    case EventKind::epoch_commit: {
        const auto& r = e.epoch_commit;
        if (config_.epoch_source == 0 || r.source != config_.epoch_source ||
            r.account != config_.identity)
            return Status::incompatible;
        auto* state = epochs_.find(r.id);
        if (!state)
            return Status::unknown_order;
        if (state->phase == EpochPhase::committed)
            return Status::duplicate;
        if (r.id != epoch_id_ || state->phase != EpochPhase::pending)
            return Status::wrong_state;
        if (risk_fault_ != Status::ok || !market_known_ ||
            market_.stamp.identity != market_identity_ || !market_.stamp.full_snapshot ||
            market_event_sequence_ <= state->begin_sequence ||
            !supervisor_.check(now_).may_increase ||
            last_reconciliation_event_ <= state->begin_sequence ||
            last_account_fact_ > last_reconciliation_event_ || unresolved_cancels_ != 0 ||
            unconfirmed_orders_ != 0)
            return Status::unavailable;
        bool open = false;
        ledger_.for_each_order([&](std::uint64_t, const OrderRecord& o) noexcept {
            if (o.state == OrderState::submitted || o.state == OrderState::accepted ||
                o.state == OrderState::cancel_pending ||
                o.state == OrderState::reconciliation_required)
                open = true;
        });
        if (open || parents_.active().live.value != 0 || parents_.active().escrow.value != 0)
            return Status::unavailable;
        refresh_capital();
        if (capital_.enabled && capital_.status != Status::ok)
            return capital_.status;
        state->phase = EpochPhase::committed;
        state->commit_sequence = e.sequence;
        native_.status = Status::unavailable;
        native_remaining_ = {};
        return Status::ok;
    }
    case EventKind::parent_start: {
        if (config_.tracking.mode != Mode::parent_execution)
            return Status::unsupported;
        const auto old = parents_.get(e.parent.id);
        if (old.mandate.id == 0 &&
            (risk_fault_ != Status::ok || unresolved_cancels_ != 0 || unconfirmed_orders_ != 0))
            return Status::unavailable;
        const auto status = parents_.start(e.parent, config_.parent.source, config_.identity, now_);
        if (status != Status::ok)
            return status;
        native_.status = Status::unavailable;
        native_remaining_ = {};
        return choose_parent_decision();
    }
    case EventKind::parent_cancel: {
        if (config_.tracking.mode != Mode::parent_execution)
            return Status::unsupported;
        const auto status =
            parents_.cancel(e.parent_cancel, config_.parent.source, config_.identity);
        if (status == Status::ok) {
            native_.status = Status::unavailable;
            native_remaining_ = {};
            cost_policy_ = {};
            target_policy_ = {};
            decision_ = {};
        }
        return status;
    }
    case EventKind::observation: {
        const auto& o = e.observation;
        if (o.stamp.identity != market_identity_ || o.stamp.available.value > now_.value) {
            supervisor_.invalidate(Status::incompatible);
            return Status::incompatible;
        }
        const auto s = supervisor_.observe(o, now_);
        if (s != Status::ok)
            return s;
        if (config_.native_control.required) {
            native_.status = Status::unavailable;
            native_remaining_ = {};
        }
        market_ = o;
        market_known_ = true;
        market_event_sequence_ = e.sequence;
        refresh_capital();
        cost_policy_ = {};
        target_policy_ = {};
        decision_ = {}; // a failed new forecast cannot leave an older target usable
        const auto equity = ledger_.liquidation_value(o.bid, o.ask);
        if (!equity)
            return equity.status;
        const auto dd = drawdown_.update(equity.value);
        if (dd != Status::ok)
            return dd;
        if (config_.tracking.mode == Mode::parent_execution)
            return choose_parent_decision();
        if (config_.published_forecast.enabled) {
            published_ = {};
            forecast_status_ = Status::unavailable;
            return Status::ok; // wait for the separately journaled causal publication
        }
        const auto f = forecast_imbalance(o, now_, config_.forecast);
        if (!f)
            return f.status;
        return choose_forecast_decision(f.value);
    }
    case EventKind::forecast:
        return receive_forecast(e);
    case EventKind::risk_update:
        return receive_risk_update(e, out);
    case EventKind::cost_update:
        return receive_cost_update(e, out);
    case EventKind::native_control: {
        if (!config_.native_control.required)
            return Status::unsupported;
        native_.status = Status::unavailable;
        native_remaining_ = {};
        const auto& c = e.native;
        if (c.id == 0 || c.id != native_counter_ + 1 || c.source != config_.native_control.source ||
            c.identity != config_.identity || c.based_on_event != sequence_ ||
            c.parent_id !=
                (config_.tracking.mode == Mode::parent_execution ? parents_.active_id() : 0) ||
            c.maximum_delta.value > config_.tracking.max_child.value ||
            c.maximum_delta.value < -config_.tracking.max_child.value ||
            c.maximum_delta.value % config_.quantity_step.value != 0)
            return Status::incompatible;
        if (c.status != Status::ok) {
            if (c.maximum_delta.value != 0 || c.valid_until != now_)
                return Status::invalid;
        } else {
            if (!market_known_ || c.market_sequence != market_.stamp.sequence ||
                c.decision_id != decision_.id || decision_.id == 0 ||
                market_.stamp.exchange.value > market_.stamp.available.value ||
                c.valid_until.value < now_.value)
                return Status::incompatible;
            const auto expiry = advance(market_.stamp.exchange, config_.native_control.ttl);
            if (!expiry || c.valid_until.value > expiry.value.value)
                return Status::invalid;
        }
        if (c.maximum_delta.value != 0) {
            if (epoch_pending())
                return Status::infeasible;
            if (native_granted_ && now_.value - native_grant_time_.value <
                                       config_.native_control.minimum_interval.value)
                return Status::infeasible;
            native_granted_ = true;
            native_grant_time_ = now_;
        }
        native_ = c;
        native_remaining_ = c.maximum_delta;
        native_counter_ = c.id;
        return Status::ok;
    }
    case EventKind::timer:
        if (closeout_active(config_.closeout, now_) &&
            now_.value < config_.closeout.deadline.value &&
            target_policy_.reason != TargetReason::scheduled_closeout_override &&
            decision_forecast_known_ &&
            validate_forecast(decision_forecast_, market_, now_) == Status::ok)
            return choose_forecast_decision(decision_forecast_);
        return Status::ok;
    case EventKind::submit: {
        const auto& r = e.order;
        if (r.quantity.value % config_.quantity_step.value != 0)
            return Status::invalid;
        if (const auto* prior = ledger_.order(r.id))
            return prior->request == r ? Status::duplicate : Status::conflict;
        if ((config_.tracking.mode == Mode::parent_execution &&
             r.parent_id != parents_.active_id()) ||
            (config_.tracking.mode == Mode::directional && r.parent_id != 0))
            return Status::incompatible;
        if (config_.tracking.mode == Mode::parent_execution) {
            const auto status = parents_.admissible(r);
            if (status != Status::ok)
                return status;
        }
        if (r.sent != now_ || r.identity != config_.identity || !market_known_ ||
            r.decision_id != decision_.id || decision_.id == 0 || decision_.basis != market_.stamp)
            return Status::invalid;
        if (now_.value < decision_.created.value ||
            now_.value - decision_.created.value > decision_ttl().value)
            return Status::stale;
        const auto p = permission();
        const auto bound = position_limit(market_, config_.risk);
        if (!bound)
            return bound.status;
        const auto suggested = suggestion(p);
        if (!suggested)
            return suggested.status;
        const auto exposure = risk_account();
        if (!exposure)
            return exposure.status;
        if (r.quantity.value <= 0 || r.quantity.value > std::abs(suggested.value.value) ||
            (r.side == Side::buy && suggested.value.value <= 0) ||
            (r.side == Side::sell && suggested.value.value >= 0) ||
            !admissible_order(exposure.value, r.side, r.quantity, bound.value, !p.may_increase))
            return Status::infeasible;
        if (config_.risk_control.enabled) {
            const auto admission = risk_execution::admit(risk_configuration(), ledger_.account(),
                                                         market_, risk_inputs_, now_, p, r.side,
                                                         r.quantity, risk_capacity(now_));
            if (admission.status != Status::ok)
                return admission.status;
        }
        if (!delivery_.has_room())
            return Status::capacity;
        Price reserve{};
        Money fee{};
        if (capital_config_.enabled) {
            const auto price = stressed_price(r.side == Side::buy ? market_.ask : market_.bid,
                                              capital_config_.price_stress_ppm, r.side);
            if (!price)
                return price.status;
            reserve = price.value;
            fee = config_.fee_per_asset;
        }
        const auto s = ledger_.submit(r, reserve, fee);
        if (s != Status::ok)
            return s;
        if (!delivery_.insert(r.id, {}))
            return Status::capacity;
        if (config_.risk_control.enabled) {
            const auto deadline = transmission_deadline(r.id);
            auto* d = delivery_.find(r.id);
            d->risk_charge = r.quantity;
            d->risk_deadline = deadline ? deadline.value : Time{};
        }
        if (config_.risk_control.pacing.enabled) {
            const auto paced = risk_pacer_.reserve(r.quantity, now_);
            if (paced != Status::ok) {
                risk_fault_ = paced;
                out.action_status = paced;
            }
        }
        ++unconfirmed_orders_;
        if (config_.tracking.mode == Mode::parent_execution) {
            const auto bound_parent = parents_.bind(r);
            if (bound_parent != Status::ok) {
                risk_fault_ = bound_parent;
                out.action_status = bound_parent;
            } else
                sync_parent_child(r.id, out);
        }
        if (config_.native_control.required)
            native_remaining_.value += r.side == Side::buy ? -r.quantity.value : r.quantity.value;
        return Status::ok;
    }
    case EventKind::transmitted: {
        auto* d = delivery_.find(e.reference);
        if (!d)
            return Status::unknown_order;
        if (d->transmitted)
            return Status::duplicate;
        d->transmitted = true;
        return Status::ok;
    }
    case EventKind::accepted: {
        const auto* o = ledger_.order(e.reference);
        if (!o)
            return Status::unknown_order;
        if (e.exchange.value < o->request.sent.value || e.exchange.value > now_.value)
            return Status::invalid;
        auto s = Status::ok;
        if (o->state != OrderState::filled && o->state != OrderState::canceled &&
            o->state != OrderState::closed)
            s = ledger_.accept(e.reference);
        if (s == Status::ok || s == Status::duplicate)
            confirm_order(e.reference);
        return s;
    }
    case EventKind::rejected: {
        const auto* o = ledger_.order(e.reference);
        if (!o)
            return Status::unknown_order;
        if (e.exchange.value < o->request.sent.value || e.exchange.value > now_.value)
            return Status::invalid;
        const auto s = ledger_.reject(e.reference);
        if (s == Status::ok || s == Status::duplicate) {
            confirm_order(e.reference);
            auto* d = delivery_.find(e.reference);
            if (d->active_cancel != 0) {
                auto* c = cancels_.find(d->active_cancel);
                c->state = CancelState::rejected;
                c->exchange = e.exchange;
                d->active_cancel = 0;
                --unresolved_cancels_;
            }
        }
        if (s == Status::ok)
            sync_parent_child(e.reference, out);
        return s;
    }
    case EventKind::cancel_request:
        return request_cancel(e.reference, out);
    case EventKind::cancel_transmitted: {
        auto* c = cancels_.find(e.reference);
        if (!c)
            return Status::unknown_order;
        if (c->transmitted)
            return Status::duplicate;
        c->transmitted = true;
        return Status::ok;
    }
    case EventKind::cancel_accepted:
    case EventKind::cancel_rejected: {
        auto* c = cancels_.find(e.reference);
        if (!c)
            return Status::unknown_order;
        const auto result =
            e.kind == EventKind::cancel_accepted ? CancelState::accepted : CancelState::rejected;
        if (e.exchange.value > now_.value)
            return Status::future;
        if (c->state == CancelState::closed_by_source)
            return Status::duplicate;
        if (c->state != CancelState::requested)
            return c->state == result && c->exchange == e.exchange ? Status::duplicate
                                                                   : Status::conflict;
        if (e.exchange.value < c->requested.value || e.exchange.value > now_.value)
            return Status::invalid;
        const auto* o = ledger_.order(c->order_id);
        Status s = Status::ok;
        if (o->state == OrderState::filled) {
            if (e.exchange.value < o->last_fill_exchange.value)
                return Status::invalid;
        } else if (config_.risk_control.enabled && result == CancelState::accepted) {
            if (e.exchange.value < o->last_fill_exchange.value)
                return Status::invalid;
            auto* d = delivery_.find(c->order_id);
            d->risk_cancel_ack = true;
            d->risk_cancel_effective = e.exchange;
        } else
            s = result == CancelState::accepted ? ledger_.cancel_ack(c->order_id, e.exchange)
                                                : ledger_.cancel_reject(c->order_id);
        if (s != Status::ok)
            return s;
        c->state = result;
        c->exchange = e.exchange;
        delivery_.find(c->order_id)->active_cancel = 0;
        --unresolved_cancels_;
        if (result == CancelState::accepted)
            confirm_order(c->order_id);
        sync_parent_child(c->order_id, out);
        return Status::ok;
    }
    case EventKind::fill: {
        if (e.fill.available.value > now_.value)
            return Status::future;
        const auto s = ledger_.apply(e.fill);
        if (s == Status::ok || s == Status::duplicate)
            confirm_order(e.fill.order_id);
        if (s == Status::ok)
            sync_parent_child(e.fill.order_id, out, e.fill.quantity.value, e.fill.exchange);
        return s;
    }
    case EventKind::fill_correction: {
        if (e.correction.available.value > now_.value)
            return Status::future;
        const auto* previous = ledger_.fill(e.correction.fill_id);
        const auto old_quantity = previous ? previous->current.quantity.value : 0;
        const auto status = ledger_.correct(e.correction, config_.accounting.correction_source);
        if (status == Status::ok) {
            const auto* current = ledger_.fill(e.correction.fill_id);
            sync_parent_child(current->original.order_id, out,
                              current->current.quantity.value - old_quantity,
                              current->original.exchange);
        }
        return status;
    }
    case EventKind::cash_posting:
        if (e.cash.available.value > now_.value)
            return Status::future;
        return ledger_.post_cash(e.cash, config_.accounting.cash_source);
    case EventKind::order_closure: {
        if (config_.risk_control.enabled) {
            const auto* d = delivery_.find(e.closure.order_id);
            if (d && d->risk_cancel_ack &&
                e.closure.through_exchange.value < d->risk_cancel_effective.value)
                return Status::conflict;
        }
        if (e.closure.available.value > now_.value)
            return Status::future;
        const auto s = ledger_.close(e.closure, config_.accounting.reconciliation_source);
        if (s == Status::ok) {
            confirm_order(e.closure.order_id);
            auto* d = delivery_.find(e.closure.order_id);
            if (d->active_cancel != 0) {
                auto* c = cancels_.find(d->active_cancel);
                c->state = CancelState::closed_by_source;
                c->exchange = e.closure.through_exchange;
                d->active_cancel = 0;
                --unresolved_cancels_;
            }
        }
        if (s == Status::ok)
            sync_parent_child(e.closure.order_id, out);
        return s;
    }
    case EventKind::borrow_update: {
        const auto& u = e.borrow;
        if (!capital_config_.enabled || capital_config_.update_source == 0)
            return Status::unsupported;
        if (u.id == 0 || u.source_id != capital_config_.update_source ||
            u.identity != config_.identity || u.max_short.value < 0 ||
            u.max_short.value > max_policy_quantity || u.available.value > now_.value)
            return Status::invalid;
        if (const auto* old = borrow_updates_.find(u.id))
            return *old == u ? Status::duplicate : Status::conflict;
        if (u.expected_revision != borrow_revision_)
            return Status::conflict;
        if (!borrow_updates_.has_room() ||
            borrow_revision_ == std::numeric_limits<std::uint64_t>::max())
            return Status::capacity;
        if (!borrow_updates_.insert(u.id, u))
            return Status::capacity;
        capital_config_.max_short = u.max_short;
        ++borrow_revision_;
        return Status::ok;
    }
    case EventKind::account_reconciliation: {
        const auto& r = e.reconciliation;
        const auto& a = ledger_.account();
        if (config_.accounting.reconciliation_source == 0)
            return Status::unsupported;
        if (r.id == 0 || r.source_id != config_.accounting.reconciliation_source ||
            r.identity != config_.identity || r.available.value > now_.value ||
            r.through_exchange.value > r.available.value)
            return Status::invalid;
        if (const auto* old = reconciliations_.find(r.id))
            return *old == r ? Status::duplicate : Status::conflict;
        if (r.through_exchange.value < reconciled_through_.value)
            return Status::invalid;
        if (risk_fault_ == Status::capacity || risk_fault_ == Status::overflow)
            return Status::unsupported;
        if (!reconciliations_.has_room())
            return Status::capacity;
        if (!market_known_ || !market_.stamp.full_snapshot ||
            market_event_sequence_ <= recovery_fence_sequence_ ||
            !supervisor_.check(now_).may_increase || unresolved_cancels_ != 0 ||
            unconfirmed_orders_ != 0)
            return Status::unavailable;
        bool open = false, coverage = true;
        ledger_.for_each_order([&](std::uint64_t, const OrderRecord& o) noexcept {
            if (o.state == OrderState::submitted || o.state == OrderState::accepted ||
                o.state == OrderState::cancel_pending ||
                o.state == OrderState::reconciliation_required)
                open = true;
            if (o.last_fill_exchange.value > r.through_exchange.value ||
                o.cancel_effective.value > r.through_exchange.value)
                coverage = false;
        });
        if (open || !coverage)
            return Status::unavailable;
        if (r.cash != a.cash || r.position != a.position || r.fees != a.fees ||
            r.financing != a.financing || r.fill_count != a.fill_count ||
            r.correction_count != a.correction_count ||
            r.cash_posting_count != a.cash_posting_count || r.borrow_revision != borrow_revision_)
            return Status::conflict;
        refresh_capital();
        const auto final_capital =
            config_.tracking.mode == Mode::parent_execution
                ? evaluate_capital(ledger_.account(), market_.bid, market_.ask, capital_config_)
                : capital_;
        if (final_capital.status != Status::ok ||
            (!epoch_pending() && (final_capital.breached || final_capital.initial_gap.value > 0)))
            return Status::infeasible;
        if (!reconciliations_.insert(r.id, r))
            return Status::capacity;
        risk_fault_ = Status::ok;
        reconciled_through_ = r.through_exchange;
        last_reconciliation_event_ = e.sequence;
        // A broker reconciliation changes the admissible state boundary.
        // Preserve cadence, but require a new native vote before submitting.
        native_.status = Status::unavailable;
        native_remaining_ = {};
        if (config_.tracking.mode == Mode::parent_execution) {
            ledger_.for_each_order([&](std::uint64_t, const OrderRecord& order) noexcept {
                if (order.request.parent_id != 0) {
                    const auto status = parents_.finalize(order);
                    if (status != Status::ok) {
                        risk_fault_ = status;
                        out.action_status = status;
                    }
                }
            });
            return choose_parent_decision();
        }
        return Status::ok;
    }
    }
    return Status::unsupported;
}
void SessionEngine::hash(std::uint64_t x) noexcept {
    for (unsigned i = 0; i < 8; ++i) {
        digest_ ^= (x >> (8 * i)) & 255U;
        digest_ *= UINT64_C(1099511628211);
    }
}
EventOutcome SessionEngine::apply(const Event& e) noexcept {
    const auto envelope = envelope_status(e);
    if (envelope == Status::duplicate) {
        auto out = last_outcome_;
        out.status = Status::duplicate;
        out.consumed = false;
        return out;
    }
    if (envelope != Status::ok) {
        EventOutcome out{};
        out.status = envelope;
        out.sequence = sequence_;
        out.digest = digest_;
        out.account = ledger_.account();
        return out;
    }
    if (config_.risk_control.pacing.enabled)
        (void)risk_pacer_.advance(e.available);
    now_ = e.available;
    EventOutcome out{};
    if (config_.tracking.mode == Mode::parent_execution)
        parents_.tick(now_);
    const bool unseen_before_coverage =
        e.kind == EventKind::fill && reconciled_through_.value != 0 &&
        e.fill.exchange.value <= reconciled_through_.value && ledger_.fill(e.fill.id) == nullptr;
    out.status = process(e, out);
    risk_after_fact(e, out.status);
    risk_pace_sync();
    const bool fact = e.kind == EventKind::fill || e.kind == EventKind::accepted ||
                      e.kind == EventKind::rejected || e.kind == EventKind::cancel_accepted ||
                      e.kind == EventKind::cancel_rejected ||
                      e.kind == EventKind::fill_correction || e.kind == EventKind::cash_posting ||
                      e.kind == EventKind::order_closure || e.kind == EventKind::borrow_update;
    if (fact && out.status == Status::ok)
        last_account_fact_ = e.sequence;
    if (fact && out.status != Status::ok && out.status != Status::duplicate)
        risk_fault_ = out.status;
    if (e.kind == EventKind::fill_correction && out.status == Status::ok)
        risk_fault_ = Status::incompatible;
    if (unseen_before_coverage && out.status == Status::ok) {
        risk_fault_ = Status::conflict;
        out.action_status = Status::conflict;
    }
    if (risk_fault_ != Status::ok && fact && out.status != Status::duplicate)
        recovery_fence_sequence_ = e.sequence;
    if (config_.tracking.mode == Mode::parent_execution)
        parents_.tick(now_);
    refresh_capital();
    refresh_parent_cost();
    if (market_known_ && risk_fault_ == Status::ok && now_.value >= market_.stamp.available.value &&
        now_.value - market_.stamp.available.value <= config_.supervision.degrade_after.value &&
        supervisor_.check(now_).state != OperationalState::suspended) {
        const auto equity = ledger_.liquidation_value(market_.bid, market_.ask);
        const auto status = equity ? drawdown_.update(equity.value) : equity.status;
        if (status != Status::ok) {
            risk_fault_ = status;
            out.action_status = status;
        }
    }
    auto p = permission();
    // An execution contradiction makes even the direction of reduction uncertain.
    // A drawdown alone preserves admissible reduction orders.
    if ((cost_runtime_.enabled && config_.tracking.mode == Mode::parent_execution &&
         parent_cost_.status != Status::ok) ||
        (e.kind == EventKind::observation && out.status != Status::ok &&
         out.status != Status::duplicate) ||
        (decision_.id != 0 && now_.value >= decision_.created.value &&
         now_.value - decision_.created.value > decision_ttl().value) ||
        (config_.published_forecast.enabled &&
         (decision_.id == 0 || decision_.status != Status::ok || forecast_status_ != Status::ok)) ||
        epoch_pending() || !supervisor_.check(now_).may_reduce || risk_fault_ != Status::ok ||
        capital_.status != Status::ok ||
        (config_.tracking.mode == Mode::parent_execution &&
         parents_.active().phase != ParentPhase::active) ||
        (config_.native_control.required && e.kind != EventKind::observation &&
         (native_.status != Status::ok || now_.value > native_.valid_until.value)))
        cancel_working(out);
    else if (!supervisor_.check(now_).may_increase)
        cancel_working(out, hold_reductions_at(now_), true);
    else if (drawdown_.breached || capital_.breached || capital_.initial_gap.value > 0)
        cancel_working(out, true);
    if (!config_.risk_control.enabled && cost_runtime_.enabled &&
        config_.tracking.mode == Mode::directional && market_known_ && decision_.id != 0) {
        const auto limit = position_limit(market_, config_.risk);
        const auto target =
            drawdown_.breached || capital_.breached ? Quantity{0} : decision_.target;
        if (limit) {
            const auto action =
                commitment_action(target, ledger_.account(), limit.value, permission(),
                                  config_.tracking, config_.quantity_step);
            if (action.cancel_buys || action.cancel_sells || unconfirmed_orders_ != 0)
                ledger_.for_each_order([&](std::uint64_t id, const OrderRecord& order) noexcept {
                    const auto* d = delivery_.find(id);
                    const bool obsolete_unsent = d && !d->transmitted && !d->venue_confirmed &&
                                                 order.request.decision_id != decision_.id;
                    const bool withdraw =
                        obsolete_unsent || (order.request.side == Side::buy ? action.cancel_buys
                                                                            : action.cancel_sells);
                    if (withdraw && (order.state == OrderState::submitted ||
                                     order.state == OrderState::accepted ||
                                     order.state == OrderState::cancel_pending ||
                                     order.state == OrderState::reconciliation_required)) {
                        const auto status = request_cancel(id, out);
                        if (status != Status::ok && status != Status::duplicate) {
                            out.action_status = status;
                            risk_fault_ = status;
                        }
                    }
                });
        }
    }
    if (config_.risk_control.enabled)
        risk_cancel_orders(out);
    out.permission = permission();
    out.safety = safety(now_);
    out.epoch = epoch();
    out.market_identity = market_identity_;
    out.account = ledger_.account();
    out.decision = decision_;
    out.target_policy = inspect_target(target_policy_, now_);
    if (config_.tracking.mode == Mode::parent_execution) {
        out.target_policy.status = Status::unsupported;
        out.target_policy.reason = TargetReason::unsupported;
    }
    out.parent_cost = parent_cost_;
    out.cost_policy = cost_policy_;
    if (cost_runtime_.enabled) {
        out.cost_status = cost_runtime_status(cost_runtime_, now_);
        out.cost_source = cost_runtime_.source;
        out.cost_version = cost_runtime_.version;
        out.cost_observed_through = cost_observed_through_;
        out.cost_provenance = cost_provenance_;
        out.cost_policy.policy = inspect_target(out.cost_policy.policy, now_);
        const auto bound = position_limit(market_, config_.risk);
        if (config_.tracking.mode == Mode::directional && decision_.id != 0 && bound) {
            const auto target =
                drawdown_.breached || capital_.breached ? Quantity{0} : decision_.target;
            out.commitment =
                commitment_action(target, ledger_.account(), bound.value, out.permission,
                                  config_.tracking, config_.quantity_step);
        }
    }
    out.forecast = published_;
    out.forecast_status = forecast_status_;
    out.native = native_;
    out.native_remaining = native_remaining_;
    if (config_.tracking.mode == Mode::parent_execution)
        out.parent = parents_.active();
    out.unresolved_cancels = unresolved_cancels_;
    out.unconfirmed_orders = unconfirmed_orders_;
    out.capital = capital_;
    out.reconciliation_required = risk_fault_ != Status::ok;
    if (market_known_) {
        const auto equity = ledger_.liquidation_value(market_.bid, market_.ask);
        if (equity)
            out.equity = equity.value;
        out.equity_fresh =
            now_.value >= market_.stamp.available.value &&
            now_.value - market_.stamp.available.value <= config_.supervision.degrade_after.value &&
            p.state != OperationalState::suspended;
        const auto bound = position_limit(market_, config_.risk);
        if (bound && decision_.id != 0 && now_.value >= decision_.created.value &&
            now_.value - decision_.created.value <= decision_ttl().value) {
            const auto delta = suggestion(out.permission);
            if (delta)
                out.suggested_delta = delta.value;
        }
    }
    if (config_.risk_control.enabled)
        risk_export(out);
    const auto wire = encode_event(e);
    last_wire_ = wire.value;
    hash(crc64(last_wire_.view()));
    hash(static_cast<std::uint64_t>(out.status));
    hash(static_cast<std::uint64_t>(out.action_status));
    hash(e.sequence);
    hash(static_cast<std::uint64_t>(out.account.cash.value));
    hash(static_cast<std::uint64_t>(out.account.position.value));
    hash(static_cast<std::uint64_t>(out.account.pending_buy.value));
    hash(static_cast<std::uint64_t>(out.account.pending_sell.value));
    hash(static_cast<std::uint64_t>(out.account.fees.value));
    hash(out.account.fill_count);
    hash(static_cast<std::uint64_t>(out.account.financing.value));
    hash(out.account.correction_count);
    hash(out.account.cash_posting_count);
    hash(static_cast<std::uint64_t>(out.account.pending_buy_cash.value));
    hash(static_cast<std::uint64_t>(out.account.pending_sell_cash.value));
    hash(static_cast<std::uint64_t>(out.account.pending_buy_fees.value));
    hash(static_cast<std::uint64_t>(out.account.pending_sell_fees.value));
    hash(static_cast<std::uint64_t>(out.capital.reason));
    hash(static_cast<std::uint64_t>(out.capital.status));
    hash(static_cast<std::uint64_t>(out.capital.cash_gap.value));
    hash(static_cast<std::uint64_t>(out.capital.initial_gap.value));
    hash(static_cast<std::uint64_t>(out.capital.maintenance_gap.value));
    hash(static_cast<std::uint64_t>(out.capital.short_gap.value));
    hash(borrow_revision_);
    hash(recovery_fence_sequence_);
    hash(reconciled_through_.value);
    if (config_.native_control.required) {
        hash(native_counter_);
        hash(native_granted_ ? 1 : 0);
        hash(native_grant_time_.value);
        hash(static_cast<std::uint64_t>(native_.status));
        hash(native_.valid_until.value);
        hash(static_cast<std::uint64_t>(native_remaining_.value));
    }
    if (config_.tracking.mode == Mode::parent_execution) {
        const auto pstate = parents_.active();
        hash(pstate.mandate.id);
        hash(static_cast<std::uint64_t>(pstate.phase));
        hash(static_cast<std::uint64_t>(pstate.stop));
        hash(static_cast<std::uint64_t>(pstate.executed.value));
        hash(static_cast<std::uint64_t>(pstate.live.value));
        hash(static_cast<std::uint64_t>(pstate.escrow.value));
        hash(static_cast<std::uint64_t>(pstate.on_time.value));
    }
    if (config_.epoch_source != 0) {
        hash(market_identity_.session);
        hash(market_identity_.generation);
        hash(market_identity_.instrument);
        hash(epoch_id_);
        hash(static_cast<std::uint64_t>(epoch().phase));
        hash(last_reconciliation_event_);
        hash(last_account_fact_);
    }
    if (cost_runtime_.enabled) {
        if (config_.tracking.mode == Mode::parent_execution) {
            hash(parent_cost_.parent_id);
            hash(static_cast<std::uint64_t>(parent_cost_.status));
            hash(parent_cost_.horizon.value);
            hash(static_cast<std::uint64_t>(parent_cost_.remaining.value));
            hash(static_cast<std::uint64_t>(parent_cost_.live.value));
            hash(static_cast<std::uint64_t>(parent_cost_.escrow.value));
        }
        hash(cost_runtime_.source);
        hash(cost_runtime_.version);
        hash(static_cast<std::uint64_t>(out.cost_status));
        hash(static_cast<std::uint64_t>(out.commitment.reason));
        hash(out.commitment.cancel_buys ? 1 : 0);
        hash(out.commitment.cancel_sells ? 1 : 0);
    }
    hash(out.decision.id);
    hash(static_cast<std::uint64_t>(out.decision.target.value));
    hash(cancel_counter_);
    hash(unresolved_cancels_);
    hash(unconfirmed_orders_);
    hash(static_cast<std::uint64_t>(out.permission.state));
    hash(static_cast<std::uint64_t>(out.permission.reason));
    if (config_.risk_control.enabled)
        risk_hash(out);
    sequence_ = e.sequence;
    out.sequence = sequence_;
    out.digest = digest_;
    out.consumed = true;
    last_outcome_ = out;
    return out;
}
} // namespace research
