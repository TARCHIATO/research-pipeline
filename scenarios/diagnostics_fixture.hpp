#pragma once
#include "history_fixture.hpp"
#include <fstream>
namespace research::qualification {
inline risk_diagnostics::State diagnostics(const ProducerFixture& f) {
    return f.runtime->risk_producer_state(*f.engine);
}
inline std::unique_ptr<ProducerFixture>
diagnostic_fixture(bool guarded = false, bool rolling = false, bool small_ceiling = false) {
    auto f = std::make_unique<ProducerFixture>(guarded);
    if (!rolling && !small_ceiling)
        return f;
    auto initial = std::move(f->inputs);
    if (rolling)
        f->config.account.risk_control.history = RiskHistoryPolicy::rolling_window;
    if (small_ceiling) {
        f->config.risk_producer.estimator.sigma_floor = {1};
        f->config.risk_producer.estimator.sigma_ceiling = {1};
    }
    f->runtime = std::make_unique<RecordedRuntime>(f->config);
    f->engine = std::make_unique<SessionEngine>(f->config.account);
    f->inputs.clear();
    f->events.clear();
    f->digests.clear();
    for (const auto& i : initial)
        (void)f->append(i);
    return f;
}
inline void diagnostic_warm(ProducerFixture& f) {
    insist(f.risk(true).source_status == Status::unavailable, "diagnostic restart warming");
    insist(f.next().source_status == Status::unavailable, "diagnostic first return");
    insist(f.next().source_status == Status::ok, "diagnostic model ready");
}
inline void diagnostic_constant(ProducerFixture& f, std::int64_t ticks) {
    f.quote_time.value += f.config.risk_producer.estimator.cadence.value;
    SourceInput i{};
    i.kind = SourceKind::batch;
    i.publish = true;
    i.count = 1;
    i.available = f.quote_time;
    i.events[0] = f.owner->replace(true, ticks, 1000, {f.quote_time.value - 105});
    insist(f.append(i).source_status == Status::ok, "diagnostic constant batch");
}
// The single export inventory is shared by tests/apps. The independent Python
// verifier reconstructs these fields from raw source/account WALs.
template <class Put> void diagnostic_fields(const risk_diagnostics::State& s, Put&& put) {
#define FIELD(name, value) put(name, static_cast<std::uint64_t>(value))
    FIELD("schema", s.version);
    FIELD("support", s.status);
    FIELD("asof", s.context.asof.value);
    FIELD("account_time", s.context.account_time.value);
    FIELD("account_sequence", s.context.account_sequence);
    FIELD("digest", s.context.account_digest);
    FIELD("account_model_status", s.context.account_model_status);
    FIELD("account_fault", s.context.account_fault);
    FIELD("publication_version", s.context.publication_version);
    FIELD("history_oldest", s.context.history_oldest);
    FIELD("history_retained", s.context.history_retained);
    FIELD("history_forgotten", s.context.history_forgotten);
    FIELD("history_exhausted", s.context.history_exhausted);
    FIELD("history_policy", s.context.history_policy);
    FIELD("service", s.context.service);
    FIELD("requires_boot", s.context.requires_boot);
    FIELD("poisoned", s.context.poisoned);
    FIELD("current_incidents", s.current_incidents);
    FIELD("recorded_incidents", s.recorded_incidents);
    FIELD("restart_needed", s.restart_needed);
    FIELD("pending_barrier", s.pending_barrier);
    FIELD("pending_refusal", s.pending_refusal);
    FIELD("in_progress", s.in_progress);
    FIELD("counter_saturated", s.counters_saturated);
    FIELD("deadline_defined", s.deadline_defined);
    FIELD("deadline", s.estimate_deadline.value);
    FIELD("expiry_observed", s.expiry_observed);
    FIELD("expiry_source", s.last_expiry.source_sequence);
    FIELD("expiry_time", s.last_expiry.available.value);
    FIELD("expiry_deadline", s.last_expiry_deadline.value);
    const auto& c = s.counters;
    FIELD("source_inputs", c.source_inputs);
    FIELD("steps", c.steps);
    FIELD("restarts", c.restart_attempts);
    FIELD("successful_restarts", c.successful_restarts);
    FIELD("samples", c.samples);
    FIELD("barriers", c.barriers);
    FIELD("updates", c.emitted_updates);
    FIELD("accepted", c.accepted_estimates);
    FIELD("account_refusals", c.account_refusals);
    FIELD("withdrawals", c.withdrawal_events);
    FIELD("duplicates", c.fresh_duplicates);
    FIELD("failed_ingestions", c.failed_ingestions);
    FIELD("expiries", c.expiry_transitions);
    FIELD("warming_steps", c.warming_steps);
    FIELD("estimate_failures", c.estimate_failures);
    const auto& p = s.last_step;
    FIELD("step_defined", p.defined);
    FIELD("barrier_defined", s.last_barrier.defined);
    FIELD("refusal_defined", s.last_refusal.defined);
    FIELD("fault_defined", s.last_fault.defined);
    FIELD("source_defined", s.last_source.defined);
    FIELD("last_action", p.action);
    FIELD("last_source", p.input.source_sequence);
    FIELD("last_event", p.input.account_sequence);
    FIELD("last_available", p.input.available.value);
    FIELD("last_cause", p.cause);
    FIELD("last_ingest", p.ingest);
    FIELD("last_estimate_status", p.estimate_status);
    FIELD("last_reason", p.estimate_reason);
    FIELD("last_account_status", p.account_status);
    FIELD("last_emitted", p.emitted_update);
    FIELD("last_valid", p.valid_inputs);
    FIELD("last_accepted", p.accepted);
    FIELD("last_expected", p.expected_version);
    FIELD("last_proposed", p.proposed_version);
    FIELD("last_account_version", p.account_version);
    FIELD("last_returns", p.returns);
    FIELD("last_flags", p.flags);
    FIELD("last_end", p.end.value);
    FIELD("last_raw_sigma", p.raw_sigma.value);
    FIELD("last_raw_volume", p.raw_volume.value);
    FIELD("barrier_kind", s.last_barrier.barrier);
    FIELD("barrier_source", s.last_barrier.input.source_sequence);
    FIELD("barrier_cause", s.last_barrier.cause);
    FIELD("refusal_source", s.last_refusal.input.source_sequence);
    FIELD("refusal_status", s.last_refusal.account_status);
    FIELD("fault_source", s.last_fault.input.source_sequence);
    FIELD("fault_ingest", s.last_fault.ingest);
    FIELD("fault_reason", s.last_fault.estimate_reason);
    FIELD("source_sequence", s.last_source.input.source_sequence);
    FIELD("source_kind", s.last_source.input.kind);
    FIELD("source_time", s.last_source.input.available.value);
    FIELD("source_status", s.last_source.status);
    FIELD("source_outputs", s.last_source.outputs);
    const auto& e = s.estimate;
    FIELD("estimate_status", e.status);
    FIELD("estimate_reason", e.reason);
    FIELD("returns", e.returns);
    FIELD("estimate_flags", e.flags);
    FIELD("begin", e.begin.value);
    FIELD("end", e.end.value);
    FIELD("sigma", e.inputs.sigma_h.value);
    FIELD("stress", e.inputs.stress_move.value);
    FIELD("exit", e.inputs.liquidation_cost.value);
    FIELD("volume", e.inputs.market_volume.value);
    FIELD("input_available", e.inputs.available.value);
    FIELD("input_until", e.inputs.valid_until.value);
    FIELD("basis_sequence", e.inputs.basis.sequence);
    FIELD("provider", e.inputs.source);
    FIELD("model_version", e.inputs.version);
    FIELD("origin", e.inputs.origin);
    FIELD("raw_sigma", e.raw_sigma.value);
    FIELD("raw_volume", e.raw_volume.value);
    FIELD("haircutted_volume", e.haircutted_volume.value);
    FIELD("squared_hi", e.squared_hi);
    FIELD("squared_lo", e.squared_lo);
    FIELD("volume_hi", e.volume_hi);
    FIELD("volume_lo", e.volume_lo);
#undef FIELD
}
inline void diagnostic_row(std::ostream& out, const risk_diagnostics::State& s,
                           bool header = false) {
    bool first = true;
    diagnostic_fields(s, [&](const char* name, std::uint64_t value) {
        if (!first)
            out << ',';
        first = false;
        if (header)
            out << name;
        else
            out << value;
    });
    out << '\n';
}
} // namespace research::qualification
