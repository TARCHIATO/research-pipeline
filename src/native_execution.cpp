#include "research/native_execution.hpp"
#include <algorithm>
namespace research::native_execution {
CoverageBytes encode_coverage(const Coverage& c) noexcept {
    CoverageBytes b{};
    std::size_t at{};
    const auto word = [&](std::uint64_t v) {
        for (unsigned i = 0; i < 8; ++i)
            b[at++] = static_cast<std::byte>(v >> (8 * i));
    };
    const auto stamp = [&](const Stamp& s) {
        for (auto n : {s.identity.session, s.identity.generation,
                       static_cast<std::uint64_t>(s.identity.instrument), s.sequence,
                       s.exchange.value, s.available.value, static_cast<std::uint64_t>(s.quality),
                       static_cast<std::uint64_t>(s.full_snapshot)})
            word(n);
    };
    for (auto n : {c.tick, c.left.value, c.right.value, c.observation, c.covered,
                   static_cast<std::uint64_t>(c.learned), static_cast<std::uint64_t>(c.cash)})
        word(n);
    stamp(c.quote.stamp);
    for (auto n :
         {c.quote.bid.value, c.quote.ask.value, c.quote.bid_size.value, c.quote.ask_size.value})
        word(static_cast<std::uint64_t>(n));
    const auto& p = c.forecast;
    for (auto n :
         {static_cast<std::uint64_t>(p.source), p.based_on_event, p.model_version, p.support})
        word(n);
    for (auto v : p.model_sha256)
        b[at++] = static_cast<std::byte>(v);
    stamp(p.basis);
    for (auto n : {p.available.value, p.valid_until.value, p.latency.value, p.horizon.value,
                   static_cast<std::uint64_t>(p.origin), static_cast<std::uint64_t>(p.reason)})
        word(n);
    for (auto n : {p.mean, p.residual_second_moment, p.q10, p.q50, p.q90})
        word(std::bit_cast<std::uint64_t>(n));
    return b;
}
Outcome Executor::run(native_run::Session& session, Case id, Hooks hooks) {
    if (!native_campaign::valid(id) || id.cohort == native_design::Cohort::train ||
        session.state().pending)
        throw std::invalid_argument("execution064 case");
    const auto& candidate = native_design::candidates()[id.candidate - 1];
    std::array<std::string, 3> envelopes;
    std::array<native_training::FitView, 3> fits;
    for (unsigned slot = 0; slot < 3; ++slot) {
        envelopes[slot] = session.committed_fit(slot);
        fits[slot] = native_training::decode_fit(envelopes[slot]);
        if (fits[slot].proof.dataset != session.state().training ||
            (slot && fits[slot].proof.rows != fits[0].proof.rows))
            throw std::invalid_argument("execution064 dataset/model bundle");
    }
    native_forecast::Config model{};
    if (candidate.policy == native_design::Policy::learned) {
        const auto bytes = fits[candidate.model_slot].model;
        model.enabled = true;
        model.model_size = static_cast<std::uint16_t>(bytes.size());
        std::copy(bytes.begin(), bytes.end(), model.model.begin());
    }
    const auto epoch = native_design::epoch(id.cohort, id.family, id.ordinal).value;
    const auto cfg = native_design::actor_config(id.candidate, epoch, model);
    const auto source = encode_source_config(native_actor::source_profile(cfg));
    const auto finance = native_financing::encode(cfg.financing);
    const auto eval = native_evaluator::encode(native_evaluator::configuration(cfg));
    if (!source || !finance || !eval)
        throw std::invalid_argument("execution064 configuration");
    std::string source_bytes(reinterpret_cast<const char*>(source.value.bytes.data()),
                             source.value.size),
        finance_bytes(reinterpret_cast<const char*>(finance.value.bytes.data()), 33),
        eval_bytes(reinterpret_cast<const char*>(eval.value.bytes.data()), 69);
    Proof proof{};
    proof.id = id;
    proof.epoch = epoch;
    proof.external = session.commitment();
    proof.source = fits[0].proof.source;
    proof.build = fits[0].proof.build;
    proof.dataset = session.state().training;
    proof.models = session.state().models;
    proof.config = provenance::sha256(source_bytes);
    proof.financing = provenance::sha256(finance_bytes);
    proof.evaluation = provenance::sha256(eval_bytes);
    if (candidate.policy == native_design::Policy::learned) {
        proof.fit = provenance::sha256(envelopes[candidate.model_slot]);
        proof.model = fits[candidate.model_slot].proof.model;
    }
    const auto score_end = native_evaluator::configuration(cfg).score_end;
    session.reserve_execution();
    session.issue(id);
    try {
        native_evaluator::Runner runner(cfg, native_evaluator::Endpoint::scheduled, hooks.sample,
                                        hooks.sample_context, hooks.actor, hooks.actor_context);
        if (hooks.ready)
            hooks.ready(hooks.ready_context, runner.actor());
        provenance::Sha256 quotes, coverage;
        for (unsigned n = 0; n < native_scenario::total; ++n) {
            const auto q = session.next();
            if (!q)
                throw std::runtime_error("execution064 source ended early");
            const auto encoded = native_scenario::encode(q.value);
            if (!encoded ||
                quotes.update({reinterpret_cast<const std::uint8_t*>(encoded.value.bytes.data()),
                               encoded.value.size}) != Status::ok)
                throw std::runtime_error("execution064 quote hash");
            if (runner.step(q.value) != Status::ok)
                throw std::runtime_error("execution064 actor step failed");
            ++proof.quotes;
            if (q.value.segment == native_scenario::Segment::score) {
                Coverage c{};
                c.tick = q.value.tick;
                c.left = q.value.available;
                c.right = {std::min(c.left.value + native_scenario::cadence, score_end.value)};
                c.cash = candidate.policy == native_design::Policy::cash;
                c.learned = candidate.policy == native_design::Policy::learned;
                const auto& actor = runner.actor();
                c.observation = actor.engine().observation_event_sequence();
                const auto* observed = actor.engine().observation();
                if (observed)
                    c.quote = *observed;
                if (c.learned) {
                    const auto* state = actor.forecast_state();
                    if (state)
                        c.forecast = state->publication;
                    c.covered = native_design::forecast_coverage(
                        c.forecast, c.quote.stamp.identity, proof.model,
                        fits[candidate.model_slot].proof.slot + 1, c.observation, c.left, c.right);
                } else if (!c.cash && observed)
                    c.covered = native_design::reference_coverage(*observed, c.left, c.right);
                proof.covered_ns += c.covered;
                const auto b = encode_coverage(c);
                if (coverage.update({reinterpret_cast<const std::uint8_t*>(b.data()), b.size()}) !=
                    Status::ok)
                    throw std::runtime_error("execution064 coverage hash");
                if (hooks.coverage)
                    hooks.coverage(hooks.coverage_context, c);
            }
        }
        if (session.next())
            throw std::runtime_error("execution064 extra source quote");
        const auto summary = runner.finish();
        const auto actor = runner.actor().view();
        if (actor.fault != Status::ok || summary.status != Status::ok || summary.hard_fault)
            throw std::runtime_error("execution064 actor/evaluator fault");
        proof.quote_hash = quotes.finish();
        if (proof.quote_hash != session.source_commitment())
            throw std::runtime_error("execution064 source mismatch");
        proof.coverage = coverage.finish();
        const auto economy = detail::economy(actor, summary);
        proof.final = provenance::sha256(economy);
        View view{proof,   source_bytes, finance_bytes, eval_bytes, model.artifact(),
                  economy, actor,        summary};
        Outcome outcome(encode_result(view));
        (void)outcome.view();
        session.complete_execution_verified(outcome);
        return outcome;
    } catch (...) {
        try {
            session.stop(provenance::sha256("execution064_failure"));
        } catch (...) {
        }
        throw;
    }
}
} // namespace research::native_execution
