#include "research/risk_consumer.hpp"
#include <algorithm>
namespace research::risk_consumer {
Intent prepare(const Frame& f, Request request) noexcept {
    Intent p{};
    p.request = request;
    p.stamp = f.context.stamp;
    p.made_at = f.context.now;
    const auto& r = f.risk;
    const auto& d = f.diagnostics;
    const auto& c = f.context;
    p.runtime_delta = r.runtime_delta;
    p.risk_incidents = r.incidents;
    p.producer_incidents = d.current_incidents;
    const auto fail = [&](Status status, Reason reason) {
        p.status = status;
        p.reason = reason;
        p.quantity = {};
        return p;
    };
    if (f.version != schema || r.version != risk_state::schema)
        return fail(Status::unsupported, Reason::unsupported);
    if (!request.order_id || request.maximum.value <= 0 ||
        request.maximum.value > max_policy_quantity)
        return fail(Status::invalid, Reason::malformed);
    if (!r.supported)
        return fail(Status::unsupported, Reason::unsupported);
    if (c.stamp.identity != r.identity || c.stamp.account_sequence != r.sequence ||
        c.stamp.account_digest != r.digest || c.stamp.account_time != r.asof ||
        c.stamp.decision != r.decision.id || c.stamp.publication != r.publication_version ||
        c.stamp.native != r.native.id)
        return fail(Status::incompatible, Reason::incoherent);
    if (c.now.value < c.stamp.account_time.value || c.now.value < c.stamp.source_time.value)
        return fail(Status::future, Reason::clock);
    if (c.poisoned)
        return fail(Status::wrong_state, Reason::unfinished);
    if (c.requires_boot)
        return fail(Status::unavailable, Reason::boot);
    if (!c.market_ready)
        return fail(Status::unavailable, Reason::market);
    if (c.producer_enabled) {
        if (d.version != risk_diagnostics::schema || d.status != Status::ok ||
            d.context.account_sequence != r.sequence || d.context.account_digest != r.digest ||
            d.context.account_time != r.asof ||
            d.context.publication_version != r.publication_version || !d.last_source.defined ||
            d.last_source.input.source_sequence != c.stamp.source_sequence ||
            d.last_source.input.available != c.stamp.source_time)
            return fail(Status::incompatible, Reason::incoherent);
        if (d.in_progress || d.context.poisoned)
            return fail(Status::wrong_state, Reason::unfinished);
        if (d.context.requires_boot)
            return fail(Status::unavailable, Reason::boot);
        if (d.restart_needed || d.pending_barrier || d.pending_refusal ||
            d.estimate.status != Status::ok || d.estimate.inputs != r.inputs)
            return fail(Status::unavailable, Reason::producer);
    }
    if (r.status != Status::ok || r.model_status != Status::ok || r.fault != Status::ok)
        return fail(r.status != Status::ok         ? r.status
                    : r.model_status != Status::ok ? r.model_status
                                                   : r.fault,
                    Reason::model);
    if (r.cost_status != Status::ok)
        return fail(r.cost_status, Reason::costs);
    if (r.decision_status != Status::ok || !r.decision.id)
        return fail(r.decision_status == Status::ok ? Status::unavailable : r.decision_status,
                    Reason::decision);
    if (c.service_required && !c.stamp.boot)
        return fail(Status::unavailable, Reason::service);
    if (r.runtime_delta.value < -max_policy_quantity || r.runtime_delta.value > max_policy_quantity)
        return fail(Status::invalid, Reason::malformed);
    if (!r.runtime_delta.value)
        return fail(Status::ok, Reason::no_action);
    p.side = r.runtime_delta.value > 0 ? Side::buy : Side::sell;
    const auto magnitude =
        r.runtime_delta.value > 0 ? r.runtime_delta.value : -r.runtime_delta.value;
    p.quantity = {std::min({magnitude, request.maximum.value, r.constraint_child.value})};
    if (p.quantity.value <= 0)
        return fail(Status::infeasible, Reason::constraints);
    if (r.native_required) {
        if (r.native_remaining.value < -max_policy_quantity ||
            r.native_remaining.value > max_policy_quantity)
            return fail(Status::invalid, Reason::malformed);
        if (r.native.status != Status::ok || !r.native.id || r.native.identity != r.identity ||
            r.native.decision_id != r.decision.id ||
            r.native.market_sequence != r.market.stamp.sequence ||
            (p.side == Side::buy ? r.native_remaining.value <= 0 : r.native_remaining.value >= 0))
            return fail(Status::unavailable, Reason::native);
        const auto left =
            p.side == Side::buy ? r.native_remaining.value : -r.native_remaining.value;
        if (left > max_policy_quantity)
            return fail(Status::invalid, Reason::malformed);
        p.quantity.value = std::min(p.quantity.value, left);
    }
    const auto fresh = risk_execution::admit(r.effective, r.account, r.market, r.inputs, c.now,
                                             c.permission, p.side, p.quantity, r.quota_used);
    if (fresh.status != Status::ok)
        return fail(fresh.status, c.permission.may_increase || c.permission.may_reduce
                                      ? Reason::constraints
                                      : Reason::permission);
    const auto check = risk_state::check_constraints(r, p.side, p.quantity);
    if (check.status != Status::ok)
        return fail(check.status, Reason::constraints);
    if (!r.model_deadline_defined || !r.decision_deadline_defined)
        return fail(Status::unavailable, Reason::decision);
    p.valid_until = {std::min({r.model_until.value, r.decision_until.value,
                               r.costs.valid_until.value, c.service_until.value,
                               fresh.reducing ? c.reduce_until.value : c.increase_until.value})};
    if (r.native_required)
        p.valid_until.value = std::min(p.valid_until.value, r.native.valid_until.value);
    if (c.producer_enabled)
        p.valid_until.value = std::min(p.valid_until.value, d.estimate.inputs.valid_until.value);
    if (c.now.value > p.valid_until.value)
        return fail(Status::stale, Reason::expired);
    p.status = Status::ok;
    p.reason = Reason::ready;
    return p;
}
Check validate(const Frame& f, const Intent& p) noexcept {
    if (p.status != Status::ok || p.reason != Reason::ready || p.quantity.value <= 0)
        return {Status::invalid, Reason::malformed};
    if (p.stamp != f.context.stamp)
        return {Status::stale, Reason::changed};
    if (p.made_at.value > f.context.now.value)
        return {Status::future, Reason::clock};
    if (f.context.now.value > p.valid_until.value)
        return {Status::stale, Reason::expired};
    auto fresh = prepare(f, p.request);
    if (fresh.status != Status::ok || fresh.reason != Reason::ready)
        return {fresh.status, fresh.reason};
    fresh.made_at = p.made_at;
    if (fresh != p)
        return {Status::incompatible, Reason::changed};
    return {Status::ok, Reason::ready};
}
} // namespace research::risk_consumer
