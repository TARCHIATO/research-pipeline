#include "research/session.hpp"
#include <algorithm>
namespace research {
namespace {
risk_state::Age age(Time now, Time then, bool known) noexcept {
    return known && then.value <= now.value ? risk_state::Age{{now.value - then.value}, true}
                                            : risk_state::Age{};
}
Time deadline(Time basis, Duration ttl) noexcept {
    return {ttl.value > UINT64_MAX - basis.value ? UINT64_MAX : basis.value + ttl.value};
}
} // namespace
risk_state::State SessionEngine::risk_state() const noexcept {
    namespace rs = research::risk_state;
    rs::State s{};
    s.identity = config_.identity;
    s.asof = now_;
    s.sequence = sequence_;
    s.digest = digest_;
    s.supported = valid_config_ && config_.risk_control.enabled;
    s.market_known = market_known_;
    s.model_available = risk_available_;
    s.accepted_model_present = risk_version_ != 0;
    s.account = ledger_.account();
    s.market = market_;
    s.declared = config_.risk_control.budget;
    s.broker_config = capital_config_;
    s.inputs = risk_inputs_;
    s.publisher = config_.risk_control.source;
    s.publication_version = risk_version_;
    s.borrow_revision = borrow_revision_;
    s.model_provenance = risk_provenance_;
    s.cost_provenance = cost_provenance_;
    s.costs = cost_runtime_;
    s.cost_observed_through = cost_observed_through_;
    s.fault = risk_fault_;
    s.cost_status =
        cost_runtime_.enabled ? cost_runtime_status(cost_runtime_, now_) : Status::unsupported;
    s.capital = capital_;
    s.drawdown = drawdown_;
    s.decision = decision_;
    s.effective_target = drawdown_.breached || capital_.breached ? Quantity{} : decision_.target;
    s.last_event_defined = sequence_ != 0;
    s.last_event_status = last_outcome_.status;
    s.last_action_status = last_outcome_.action_status;
    s.runtime_delta = last_outcome_.suggested_delta;
    s.safety = sequence_ ? last_outcome_.safety : safety(now_);
    s.native_required = config_.native_control.required;
    s.native = native_;
    s.native_remaining = native_remaining_;
    s.next_native_grant = now_;
    if (s.native_required && native_granted_) {
        Time t{};
        if (config_.native_control.minimum_interval.value > UINT64_MAX - native_grant_time_.value)
            s.native_grant_overflow = true;
        else {
            t = deadline(native_grant_time_, config_.native_control.minimum_interval);
            s.next_native_grant.value = std::max(now_.value, t.value);
        }
    }
    s.unresolved_cancels = unresolved_cancels_;
    s.unconfirmed_orders = unconfirmed_orders_;
    s.quote_age = age(now_, market_.stamp.available, market_known_);
    s.model_age = age(now_, risk_inputs_.available, s.accepted_model_present);
    s.basis_age = age(now_, risk_inputs_.basis.available, s.accepted_model_present);
    if (s.accepted_model_present) {
        s.model_deadline_defined = true;
        s.model_until = risk_inputs_.valid_until;
        s.model_until.value = std::min(
            {s.model_until.value,
             deadline(risk_inputs_.available, config_.risk_control.budget.input_ttl).value,
             deadline(risk_inputs_.basis.available, config_.risk_control.budget.input_ttl).value});
        if (market_known_)
            s.model_until.value = std::min(
                s.model_until.value,
                deadline(market_.stamp.available, config_.risk_control.budget.input_ttl).value);
    }
    if (decision_.id) {
        s.decision_deadline_defined = true;
        s.decision_until = deadline(decision_.created, decision_ttl());
        s.decision_status = decision_.status;
        if (s.decision_status == Status::ok &&
            (decision_.basis != market_.stamp || now_.value < decision_.created.value))
            s.decision_status = Status::incompatible;
        if (s.decision_status == Status::ok && now_.value > s.decision_until.value)
            s.decision_status = Status::stale;
    }
    if (market_known_) {
        const auto e = ledger_.liquidation_value(market_.bid, market_.ask);
        s.equity_status = e.status;
        if (e)
            s.equity = e.value;
        s.equity_fresh = e && s.quote_age.defined &&
                         s.quote_age.value.value <= config_.supervision.degrade_after.value &&
                         s.safety.permission.state != OperationalState::suspended;
    }
    s.pacing_enabled = config_.risk_control.pacing.enabled;
    if (s.supported) {
        s.effective = risk_configuration();
        s.quota_used = risk_capacity(now_);
        s.model_status = market_known_ && risk_available_ ? Status::ok : Status::unavailable;
        if (s.model_status == Status::ok) {
            s.view = risk_execution::inspect(s.effective, s.account, s.market, s.inputs, now_);
            s.model_status = s.view.status;
        } else
            s.view.status = s.model_status;
        s.status = s.model_status == Status::ok && s.fault != Status::ok ? s.fault : s.model_status;
        if (sequence_) {
            s.plan = last_outcome_.risk_plan;
            s.liquidation = last_outcome_.liquidation;
            s.pacing = last_outcome_.risk_pacing;
        }
        if (s.model_status == Status::ok) {
            s.quota_remaining = {std::max<std::int64_t>(0, s.view.risk.liquidation_capacity.value -
                                                               s.quota_used.value)};
            s.constraint_child = {std::min(s.view.child.value, s.quota_remaining.value)};
            if (s.pacing_enabled)
                s.constraint_child.value =
                    std::min(s.constraint_child.value,
                             s.pacing.status == Status::ok ? s.pacing.available.value : 0);
        }
    } else {
        s.status = valid_config_ ? Status::unsupported : Status::invalid;
        s.model_status = s.status;
    }
    const auto flag = [&](rs::Incident f, bool set) {
        if (set)
            s.incidents |= static_cast<std::uint32_t>(f);
    };
    flag(rs::unsupported, !s.supported);
    flag(rs::missing_market, !s.market_known);
    flag(rs::missing_model, !s.model_available);
    flag(rs::unusable_model, s.supported && s.model_status != Status::ok);
    flag(rs::account_fault, s.fault != Status::ok);
    flag(rs::unusable_cost, s.supported && s.cost_status != Status::ok);
    flag(rs::unusable_decision, s.supported && s.decision_status != Status::ok);
    flag(rs::capital_breach,
         s.capital.enabled && (s.capital.status != Status::ok || s.capital.breached ||
                               s.capital.initial_gap.value > 0));
    flag(rs::drawdown_latch, s.drawdown.breached);
    flag(rs::constraint_breach, s.model_status == Status::ok && s.view.breached != 0);
    flag(rs::no_capacity,
         s.model_status == Status::ok && s.view.risk.liquidation_capacity.value == 0);
    flag(rs::retained_quota_full, s.model_status == Status::ok &&
                                      s.quota_used.value >= s.view.risk.liquidation_capacity.value);
    flag(rs::pacing_unusable, s.pacing_enabled && s.pacing.status != Status::ok);
    flag(rs::pacing_empty,
         s.pacing_enabled && s.pacing.status == Status::ok && s.pacing.available.value == 0);
    flag(rs::native_unusable, s.native_required && (s.native.status != Status::ok ||
                                                    now_.value > s.native.valid_until.value));
    flag(rs::native_empty, s.native_required && s.native_remaining.value == 0);
    flag(rs::increase_blocked, !s.safety.permission.may_increase);
    flag(rs::reduction_blocked, !s.safety.permission.may_reduce);
    flag(rs::pending_cancel, s.unresolved_cancels != 0);
    flag(rs::unconfirmed_order, s.unconfirmed_orders != 0);
    flag(rs::last_event_issue, s.last_event_defined && s.last_event_status != Status::ok &&
                                   s.last_event_status != Status::duplicate);
    flag(rs::last_action_issue, s.last_event_defined && s.last_action_status != Status::ok &&
                                    s.last_action_status != Status::duplicate);
    return s;
}
} // namespace research
namespace research::risk_state {
Check check_constraints(const State& s, Side side, Quantity q) noexcept {
    Check out{};
    if (s.version != schema ||
        s.capital_convention != CapitalConvention::pending_fill_corners_stressed_equity ||
        s.risk_convention != RiskConvention::worst_pending_absolute_move_over_horizon ||
        s.equity_convention != EquityConvention::ledger_bid_ask_without_additional_exit_fees) {
        out.status = Status::unsupported;
        return out;
    }
    if (!s.supported) {
        out.status = Status::unsupported;
        return out;
    }
    if (s.status != Status::ok) {
        out.status = s.status;
        return out;
    }
    if ((side != Side::buy && side != Side::sell) || q.value <= 0 ||
        q.value > max_policy_quantity) {
        out.status = Status::invalid;
        return out;
    }
    out.admission = risk_execution::admit(s.effective, s.account, s.market, s.inputs, s.asof,
                                          s.safety.permission, side, q, s.quota_used);
    out.status = out.admission.status;
    if (out.status != Status::ok)
        return out;
    if (s.pacing_enabled && (s.pacing.status != Status::ok || q.value > s.pacing.available.value)) {
        out.status = s.pacing.status == Status::ok ? Status::infeasible : s.pacing.status;
        return out;
    }
    const auto price = stressed_price(side == Side::buy ? s.market.ask : s.market.bid,
                                      s.broker_config.price_stress_ppm, side);
    if (!price) {
        out.status = price.status;
        return out;
    }
    const auto proposal =
        reserve_proposal(s.account, side, q, price.value, s.effective.policy.costs.fee_per_asset);
    if (!proposal) {
        out.status = proposal.status;
        return out;
    }
    out.broker_before = evaluate_capital(s.account, s.market.bid, s.market.ask, s.broker_config);
    out.broker_after =
        evaluate_capital(proposal.value, s.market.bid, s.market.ask, s.broker_config);
    if (!admissible_capital(out.broker_before, out.broker_after, out.admission.reducing))
        out.status = Status::infeasible;
    return out;
}
} // namespace research::risk_state
