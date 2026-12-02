#include "research/native_trace.hpp"
#include "../scenarios/family_output.hpp"
#include <algorithm>
#include <locale>
namespace research::native_trace {
Receipt Exporter::run(native_run::Session& session, Case id, Diagnostics diagnostics) {
    const auto payload = session.committed_execution(id);
    const auto a = native_execution::decode_archive_result(payload);
    const auto& w = a.durable;
    if (w.result.proof.id != id)
        throw std::invalid_argument("trace067 source case");
    native_forecast::Config model{};
    if (!w.result.model.empty()) {
        model.enabled = true;
        model.model_size = static_cast<std::uint16_t>(w.result.model.size());
        std::copy(w.result.model.begin(), w.result.model.end(), model.model.begin());
    }
    const auto cfg = native_design::actor_config(id.candidate, w.result.proof.epoch, model);
    const auto before = session.state();
    try {
        const auto path = session.begin_trace_export(id, diagnostics);
        Receipt receipt{};
        {
            WriteBudget budget;
            struct Context {
                native_run::Session& session;
                Diagnostics diag;
                std::uint32_t writes{};
            };
            Context context{session, diagnostics};
            auto poll = [](void* p, std::uint64_t n) {
                auto& c = *static_cast<Context*>(p);
                c.session.trace_checkpoint(n);
                c.diag.notify(TracePhase::output_planned, ++c.writes);
            };
            GzipBuffer timeline(path / std::string(filenames[0]), budget, poll, &context),
                points(path / std::string(filenames[1]), budget, poll, &context),
                coverage(path / std::string(filenames[2]), budget, poll, &context);
            diagnostics.notify(TracePhase::streams_opened);
            std::ostream t(&timeline), p(&points), c(&coverage);
            t.imbue(std::locale::classic());
            p.imbue(std::locale::classic());
            c.imbue(std::locale::classic());
            t << std::setprecision(17);
            p << std::setprecision(17);
            qualification::family_output::Trace trace{t, id.candidate};
            qualification::family_output::Points samples{
                p, native_evaluator::configuration(cfg).begin};
            struct State {
                native_run::Session& session;
                qualification::family_output::Trace& trace;
                qualification::family_output::Points& points;
                std::ostream& coverage;
                const native_execution::Proof& proof;
                native_design::Candidate candidate;
                Time end;
                std::uint64_t version, covered{}, quotes{};
                bool failed{};
                static void ready(void* p, const native_actor::Actor& a) noexcept {
                    static_cast<State*>(p)->trace.owner = &a;
                }
                static void step(void* p, const native_scenario::Quote& q,
                                 const native_actor::Actor& actor) noexcept {
                    auto& s = *static_cast<State*>(p);
                    ++s.quotes;
                    if (q.segment != native_scenario::Segment::score)
                        return;
                    try {
                        native_execution::Coverage c{};
                        c.tick = q.tick;
                        c.left = q.available;
                        c.right = {std::min(c.left.value + native_scenario::cadence, s.end.value)};
                        c.cash = s.candidate.policy == native_design::Policy::cash;
                        c.learned = s.candidate.policy == native_design::Policy::learned;
                        c.observation = actor.engine().observation_event_sequence();
                        const auto* observed = actor.engine().observation();
                        if (observed)
                            c.quote = *observed;
                        if (c.learned) {
                            const auto* forecast = actor.forecast_state();
                            if (forecast)
                                c.forecast = forecast->publication;
                            c.covered = native_design::forecast_coverage(
                                c.forecast, c.quote.stamp.identity, s.proof.model, s.version,
                                c.observation, c.left, c.right);
                        } else if (!c.cash && observed)
                            c.covered =
                                native_design::reference_coverage(*observed, c.left, c.right);
                        s.covered += c.covered;
                        const auto b = native_execution::encode_coverage(c);
                        s.coverage.write(reinterpret_cast<const char*>(b.data()),
                                         static_cast<std::streamsize>(b.size()));
                        s.failed = s.failed || !s.coverage.good();
                    } catch (...) {
                        s.failed = true;
                    }
                }
                static void check(void* p) {
                    auto& s = *static_cast<State*>(p);
                    if (s.failed || s.trace.failed || s.points.failed || !s.trace.stream.good() ||
                        !s.points.out.good() || !s.coverage.good())
                        throw std::runtime_error("trace067 output failure");
                    s.session.trace_checkpoint(0);
                }
            } state{
                session,
                trace,
                samples,
                c,
                w.result.proof,
                native_design::candidates()[id.candidate - 1],
                native_evaluator::configuration(cfg).score_end,
                native_execution::selected_version(native_design::candidates()[id.candidate - 1])};
            native_execution::ArchiveReader input(
                session.archived_wal_path(id), w.wal, a.archive,
                [](void* p, std::uint64_t) { State::check(p); }, &state);
            native_actor_journal::Observers observers{&qualification::family_output::Points::see,
                                                      &samples,
                                                      &qualification::family_output::Trace::observe,
                                                      &trace,
                                                      &State::step,
                                                      &state,
                                                      &State::ready,
                                                      &state};
            auto wal =
                std::unique_ptr<native_actor_journal::Durable>(new native_actor_journal::Durable(
                    {}, cfg, native_evaluator::Endpoint::scheduled, false, TailPolicy::reject,
                    nullptr, nullptr, observers, true, &State::check, &state, &input, true));
            const auto summary = wal->finish();
            State::check(&state);
            if (native_actor_journal::final_digest(wal->view(), summary) != w.result.proof.final ||
                wal->last_output() != w.wal.last_output || wal->commands() != w.wal.commands ||
                wal->recovery().verified_bytes != w.wal.bytes ||
                wal->recovery().completed_uncommitted || wal->recovery().truncated_bytes ||
                state.quotes != w.result.proof.quotes ||
                state.covered != w.result.proof.covered_ns || session.state() != before)
                throw std::runtime_error("trace067 replay mismatch");
            receipt.id = id;
            receipt.case_result = provenance::sha256(payload);
            receipt.source = w.result.proof.source;
            receipt.build = w.result.proof.build;
            receipt.format = provenance::sha256(format_contract);
            receipt.streams = {timeline.finish(), points.finish(), coverage.finish()};
            if (receipt.streams[2].raw_sha != w.result.proof.coverage ||
                receipt.streams[2].raw != 368ULL * native_scenario::score)
                throw std::runtime_error("trace067 coverage mismatch");
        }
        diagnostics.notify(TracePhase::streams_synced);
        SealedTrace sealed(encode_receipt(receipt));
        session.publish_trace(sealed, diagnostics);
        return receipt;
    } catch (...) {
        session.abort_trace_export();
        throw;
    }
}
} // namespace research::native_trace
