#include "research/risk_diagnostics.hpp"
#include <algorithm>
namespace research::risk_diagnostics {
namespace {
std::uint64_t step_incidents(const Report& r, bool pending) noexcept {
    std::uint64_t flags{};
    if (r.estimate_reason == risk_estimator::Reason::warming)
        flags |= warming;
    if (pending)
        flags |= barrier_pending | restart_required;
    if (r.estimate_reason == risk_estimator::Reason::broken_stream && !pending)
        flags |= broken_stream | restart_required;
    if (r.estimate_status == Status::stale)
        flags |= expired;
    if (r.estimate_reason == risk_estimator::Reason::sigma_above_ceiling)
        flags |= sigma_rejected;
    if (r.estimate_reason == risk_estimator::Reason::numeric ||
        r.estimate_status == Status::overflow)
        flags |= numeric;
    if (r.estimate_status == Status::future)
        flags |= future;
    if (r.emitted_update && !r.valid_inputs)
        flags |= withdrawal;
    if (r.emitted_update && r.valid_inputs && r.account_status != Status::ok)
        flags |= account_refused;
    return flags;
}
bool same_estimate(const risk_estimator::Estimate& a, const risk_estimator::Estimate& b) noexcept {
    return a.status == b.status && a.reason == b.reason && a.inputs == b.inputs &&
           a.returns == b.returns && a.flags == b.flags && a.begin == b.begin && a.end == b.end &&
           a.raw_sigma == b.raw_sigma && a.raw_volume == b.raw_volume &&
           a.haircutted_volume == b.haircutted_volume && a.squared_hi == b.squared_hi &&
           a.squared_lo == b.squared_lo && a.volume_hi == b.volume_hi && a.volume_lo == b.volume_lo;
}
} // namespace
void Monitor::begin(Meta input) noexcept {
    if (!state_.config.enabled)
        return;
    state_.in_progress = true;
    state_.unfinished_input = input;
    if (state_.deadline_defined && !state_.expiry_observed &&
        input.available.value > state_.estimate_deadline.value) {
        state_.expiry_observed = true;
        state_.last_expiry = input;
        state_.last_expiry_deadline = state_.estimate_deadline;
        count(state_.counters.expiry_transitions);
        state_.recorded_incidents |= expired;
    }
}
void Monitor::finish(Meta input, Status status, std::uint64_t outputs, bool blocked) noexcept {
    if (!state_.config.enabled)
        return;
    count(state_.counters.source_inputs);
    state_.last_source = {true, input, status, outputs};
    state_.in_progress = false;
    state_.unfinished_input = {};
    if (status != Status::ok && status != Status::duplicate)
        state_.recorded_incidents |= source_issue;
    if (blocked)
        state_.recorded_incidents |= service_blocked;
}
void Monitor::observe(Action action, Barrier barrier, Status cause,
                      const risk_producer::Proposal& p, Meta input, Status account,
                      std::uint64_t version) noexcept {
    if (!state_.config.enabled)
        return;
    count(state_.counters.steps);
    Report r{};
    r.defined = true;
    r.action = action;
    r.barrier = barrier;
    r.cause = cause;
    r.input = input;
    r.ingest = p.ingest;
    r.estimate_status = p.estimate.status;
    r.estimate_reason = p.estimate.reason;
    r.account_status = account;
    r.account_version = version;
    r.emitted_update = p.publish;
    r.valid_inputs = p.publish && p.update.inputs.source != 0;
    r.accepted = r.valid_inputs && account == Status::ok;
    r.expected_version = p.update.expected_version;
    r.proposed_version = p.publish ? p.update.version : 0;
    r.returns = p.estimate.returns;
    r.flags = p.estimate.flags;
    r.begin = p.estimate.begin;
    r.end = p.estimate.end;
    r.raw_sigma = p.estimate.raw_sigma;
    r.raw_volume = p.estimate.raw_volume;
    r.haircutted_volume = p.estimate.haircutted_volume;
    if (action == Action::restart) {
        count(state_.counters.restart_attempts);
        if (p.ingest == Status::ok) {
            count(state_.counters.successful_restarts);
            state_.pending_barrier = false;
        }
    } else if (action == Action::sample)
        count(state_.counters.samples);
    else if (action == Action::barrier) {
        count(state_.counters.barriers);
        state_.pending_barrier = true;
    }
    if (p.publish) {
        count(state_.counters.emitted_updates);
        if (!r.valid_inputs)
            count(state_.counters.withdrawal_events);
        else if (r.accepted)
            count(state_.counters.accepted_estimates);
        else
            count(state_.counters.account_refusals);
    } else if (p.ingest == Status::duplicate)
        count(state_.counters.fresh_duplicates);
    if (action != Action::barrier && p.ingest != Status::ok && p.ingest != Status::duplicate)
        count(state_.counters.failed_ingestions);
    state_.deadline_defined = false;
    state_.estimate_deadline = {};
    state_.expiry_observed = false;
    if (p.estimate.status == Status::ok) {
        const auto until = advance(p.estimate.end, state_.config.estimator.ttl);
        if (until) {
            r.deadline = until.value;
            r.deadline_defined = true;
            state_.estimate_deadline = until.value;
            state_.deadline_defined = true;
        }
    }
    if (r.estimate_reason == risk_estimator::Reason::warming)
        count(state_.counters.warming_steps);
    if (r.estimate_reason == risk_estimator::Reason::sigma_above_ceiling ||
        r.estimate_reason == risk_estimator::Reason::numeric)
        count(state_.counters.estimate_failures);
    if (r.accepted)
        state_.pending_refusal = false;
    else if (r.emitted_update && r.valid_inputs) {
        state_.pending_refusal = true;
        state_.last_refusal = r;
    }
    if (action != Action::barrier &&
        ((p.ingest != Status::ok && p.ingest != Status::duplicate) ||
         r.estimate_reason == risk_estimator::Reason::sigma_above_ceiling ||
         r.estimate_reason == risk_estimator::Reason::numeric))
        state_.last_fault = r;
    state_.last_step = r;
    if (action == Action::barrier)
        state_.last_barrier = r;
    state_.recorded_incidents |= step_incidents(r, state_.pending_barrier);
}
Time Monitor::asof(Time account_time) const noexcept {
    auto now = std::max(account_time.value, state_.last_source.input.available.value);
    if (state_.in_progress)
        now = std::max(now, state_.unfinished_input.available.value);
    return {now};
}
State Monitor::read(const risk_estimator::Estimate& estimate, Context context,
                    bool restart) const noexcept {
    auto s = state_;
    s.context = context;
    s.estimate = estimate;
    s.current_incidents = 0;
    if (!s.config.enabled) {
        s.current_incidents = unsupported;
        return s;
    }
    s.restart_needed = restart || estimate.reason == risk_estimator::Reason::broken_stream ||
                       estimate.reason == risk_estimator::Reason::not_started;
    if (!s.last_step.defined)
        s.current_incidents |= not_started;
    if (s.restart_needed)
        s.current_incidents |= restart_required;
    if (s.pending_barrier)
        s.current_incidents |= barrier_pending;
    if (estimate.reason == risk_estimator::Reason::warming)
        s.current_incidents |= warming;
    if (estimate.reason == risk_estimator::Reason::broken_stream && !s.pending_barrier &&
        s.last_step.defined)
        s.current_incidents |= broken_stream;
    if (estimate.status == Status::stale || s.expiry_observed)
        s.current_incidents |= expired;
    if (estimate.reason == risk_estimator::Reason::sigma_above_ceiling)
        s.current_incidents |= sigma_rejected;
    if (estimate.reason == risk_estimator::Reason::numeric || estimate.status == Status::overflow)
        s.current_incidents |= numeric;
    if (estimate.status == Status::future)
        s.current_incidents |= future;
    if (s.last_step.emitted_update && !s.last_step.valid_inputs)
        s.current_incidents |= withdrawal;
    if (s.pending_refusal)
        s.current_incidents |= account_refused;
    if (s.last_source.defined && s.last_source.status != Status::ok &&
        s.last_source.status != Status::duplicate)
        s.current_incidents |= source_issue;
    if (context.service_required && context.service != ServicePhase::admitted)
        s.current_incidents |= service_blocked;
    if (context.requires_boot)
        s.current_incidents |= boot_required;
    if (s.in_progress || context.poisoned)
        s.current_incidents |= incomplete;
    if (s.counters_saturated)
        s.current_incidents |= counter_saturated;
    if (context.account_model_status != Status::ok || context.account_fault != Status::ok)
        s.current_incidents |= account_model_issue;
    return s;
}
bool equal(const State& a, const State& b) noexcept {
    return a.version == b.version && a.status == b.status && a.config == b.config &&
           a.publisher == b.publisher && a.context == b.context &&
           same_estimate(a.estimate, b.estimate) && a.counters == b.counters &&
           a.last_step == b.last_step && a.last_barrier == b.last_barrier &&
           a.last_refusal == b.last_refusal && a.last_fault == b.last_fault &&
           a.last_expiry == b.last_expiry && a.last_expiry_deadline == b.last_expiry_deadline &&
           a.last_source == b.last_source && a.unfinished_input == b.unfinished_input &&
           a.estimate_deadline == b.estimate_deadline &&
           a.current_incidents == b.current_incidents &&
           a.recorded_incidents == b.recorded_incidents && a.restart_needed == b.restart_needed &&
           a.pending_barrier == b.pending_barrier && a.pending_refusal == b.pending_refusal &&
           a.in_progress == b.in_progress && a.counters_saturated == b.counters_saturated &&
           a.deadline_defined == b.deadline_defined && a.expiry_observed == b.expiry_observed;
}
} // namespace research::risk_diagnostics
