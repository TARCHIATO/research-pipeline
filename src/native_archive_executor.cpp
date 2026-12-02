#include "research/native_archive.hpp"
#include <algorithm>
namespace research::native_execution {
ArchivedOutcome ArchiveExecutor::run(native_run::Session& session, Case id, Hooks hooks) {
    if (!native_campaign::valid(id) || id.cohort == native_design::Cohort::train ||
        session.state().pending)
        throw std::invalid_argument("wal065 case");
    const auto& candidate = native_design::candidates()[id.candidate - 1];
    std::array<std::string, 3> envelopes;
    std::array<native_training::FitView, 3> fits;
    for (unsigned slot = 0; slot < 3; ++slot) {
        envelopes[slot] = session.committed_fit(slot);
        fits[slot] = native_training::decode_fit(envelopes[slot]);
        if (fits[slot].proof.dataset != session.state().training ||
            (slot && fits[slot].proof.rows != fits[0].proof.rows))
            throw std::invalid_argument("wal065 dataset/model bundle");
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
        throw std::invalid_argument("wal065 configuration");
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
    struct State {
        Proof& proof;
        native_design::Candidate candidate;
        Time score_end;
        std::uint64_t version;
        provenance::Sha256 coverage;
        Hooks hooks;
        bool failed{};
        static void step(void* p, const native_scenario::Quote& q,
                         const native_actor::Actor& actor) noexcept {
            auto& state = *static_cast<State*>(p);
            ++state.proof.quotes;
            if (q.segment == native_scenario::Segment::score) {
                Coverage c{};
                c.tick = q.tick;
                c.left = q.available;
                c.right = {
                    std::min(c.left.value + native_scenario::cadence, state.score_end.value)};
                c.cash = state.candidate.policy == native_design::Policy::cash;
                c.learned = state.candidate.policy == native_design::Policy::learned;

                c.observation = actor.engine().observation_event_sequence();
                const auto* observed = actor.engine().observation();
                if (observed)
                    c.quote = *observed;
                if (c.learned) {
                    const auto* forecast = actor.forecast_state();
                    if (forecast)
                        c.forecast = forecast->publication;
                    c.covered = native_design::forecast_coverage(c.forecast, c.quote.stamp.identity,
                                                                 state.proof.model, state.version,
                                                                 c.observation, c.left, c.right);
                } else if (!c.cash && observed)
                    c.covered = native_design::reference_coverage(*observed, c.left, c.right);
                state.proof.covered_ns += c.covered;
                const auto b = encode_coverage(c);
                if (state.coverage.update(
                        {reinterpret_cast<const std::uint8_t*>(b.data()), b.size()}) != Status::ok)
                    state.failed = true;
                if (state.hooks.coverage)
                    state.hooks.coverage(state.hooks.coverage_context, c);
            }
        }
    } state{proof, candidate, score_end, selected_version(candidate), {}, hooks, false};
    const auto path = session.reserve_archived_wal(id);
    session.issue(id);
    try {
        native_actor_journal::Observers observers{hooks.sample, hooks.sample_context,
                                                  hooks.actor,  hooks.actor_context,
                                                  &State::step, &state};
        session.actor_wal_checkpoint(333 + source_bytes.size());
        auto wal = native_actor_journal::Durable::create_observed(
            path, cfg, native_evaluator::Endpoint::scheduled, observers);
        if (hooks.ready)
            hooks.ready(hooks.ready_context, wal->actor());
        provenance::Sha256 quotes;
        std::array<native_scenario::Quote, 256> batch{};
        for (unsigned offset = 0; offset < native_scenario::total;) {
            const auto count = std::min<unsigned>(256, native_scenario::total - offset);
            for (unsigned n = 0; n < count; ++n) {
                const auto q = session.next();
                if (!q)
                    throw std::runtime_error("wal065 source early");
                batch[n] = q.value;
                const auto b = native_scenario::encode(q.value);
                if (!b ||
                    quotes.update({reinterpret_cast<const std::uint8_t*>(b.value.bytes.data()),
                                   b.value.size}) != Status::ok)
                    throw std::runtime_error("wal065 source hash");
            }
            session.actor_wal_checkpoint(198 + 73 * count);
            wal->append(std::span(batch).first(count));
            if (state.failed)
                throw std::runtime_error("wal065 coverage observer");
            session.actor_wal_checkpoint(0);
            offset += count;
        }
        if (session.next())
            throw std::runtime_error("wal065 extra source quote");
        session.actor_wal_checkpoint(198);
        const auto summary = wal->finish();
        const auto actor = wal->view();
        if (actor.fault != Status::ok || summary.status != Status::ok || summary.hard_fault)
            throw std::runtime_error("wal065 actor/evaluator fault");
        proof.quote_hash = quotes.finish();
        if (proof.quote_hash != session.source_commitment())
            throw std::runtime_error("wal065 source mismatch");
        proof.coverage = state.coverage.finish();
        const auto economy = detail::economy(actor, summary);
        proof.final = provenance::sha256(economy);
        View view{proof,   source_bytes, finance_bytes, eval_bytes, model.artifact(),
                  economy, actor,        summary};
        WalInfo info{};
        info.commands = wal->commands();
        info.last_output = wal->last_output();
        wal.reset();
        info.bytes = std::filesystem::file_size(path);
        info.hash = native_design::file_hash(path);
        const auto durable = encode_wal_result(encode_result(view), info);
        const auto stored = compress_wal(
            path, session.archived_wal_path(id), info,
            [](void* p, std::uint64_t n) {
                static_cast<native_run::Session*>(p)->archive_checkpoint(n);
            },
            &session);
        ArchivedOutcome outcome(encode_archive_result(durable, stored));
        (void)outcome.view();
        session.complete_archived_execution(outcome);
        if (session.reclaim_archived_wals() != info.bytes)
            throw std::runtime_error("archive066 reclaim count");
        return outcome;
    } catch (...) {
        try {
            session.stop(provenance::sha256("wal065_failure"));
        } catch (...) {
        }
        throw;
    }
}
Replay ArchiveExecutor::verify(native_run::Session& session, Case id) {
    const auto payload = session.committed_execution(id);
    const auto archived = decode_archive_result(payload);
    const auto& w = archived.durable;
    if (w.result.proof.id != id)
        throw std::invalid_argument("wal065 verify identity");
    const auto path = session.archived_wal_path(id);
    inspect_archive(path, archived);
    native_forecast::Config model{};
    if (!w.result.model.empty()) {
        model.enabled = true;
        model.model_size = static_cast<std::uint16_t>(w.result.model.size());
        std::copy(w.result.model.begin(), w.result.model.end(), model.model.begin());
    }
    const auto cfg = native_design::actor_config(id.candidate, w.result.proof.epoch, model);
    const auto before = session.state();
    const auto bytes = session.owned_bytes();
    const auto poll = [](void* p) { static_cast<native_run::Session*>(p)->checkpoint(); };
    ArchiveReader input(
        path, w.wal, archived.archive,
        [](void* p, std::uint64_t) { static_cast<native_run::Session*>(p)->checkpoint(); },
        &session);
    auto wal = native_actor_journal::Durable::verify_closed_input(
        input, cfg, native_evaluator::Endpoint::scheduled, poll, &session);
    const auto summary = wal->finish();
    const auto final = native_actor_journal::final_digest(wal->view(), summary);
    if (final != w.result.proof.final || wal->last_output() != w.wal.last_output ||
        wal->commands() != w.wal.commands || wal->recovery().verified_bytes != w.wal.bytes ||
        wal->recovery().completed_uncommitted || wal->recovery().truncated_bytes ||
        session.state() != before || session.owned_bytes() != bytes)
        throw std::runtime_error("wal065 replay witness");
    return {w.wal.hash, final, w.wal.bytes, wal->commands(), wal->view().quotes};
}
} // namespace research::native_execution
