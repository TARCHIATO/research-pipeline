#include "../scenarios/diagnostics_fixture.hpp"
#include <iostream>
#include <sstream>
#include <sys/wait.h>
#include <unistd.h>
using namespace research;
using namespace research::qualification;
namespace rd = research::risk_diagnostics;
namespace {
unsigned checks{};
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
void contract() {
    auto c = producer_config();
    c.risk_producer = {};
    RecordedRuntime disabled(c);
    auto core = std::make_unique<SessionEngine>(c.account);
    const auto d = disabled.risk_producer_state(*core);
    CHECK(d.status == Status::unsupported && d.current_incidents == rd::unsupported &&
          d.counters.source_inputs == 0);
    SourceInput timer{};
    timer.kind = SourceKind::timer;
    timer.available = {1};
    timer.sequence = 1;
    (void)disabled.apply(
        timer, [&]() -> const SessionEngine& { return *core; },
        [&](const Event& e) { return core->apply(e); });
    CHECK(disabled.risk_producer_state(*core).counters.source_inputs == 0 && core->sequence() > 0);

    auto f = diagnostic_fixture();
    auto s = diagnostics(*f);
    CHECK(s.status == Status::ok && s.version == 1 && s.config == f->config.risk_producer);
    CHECK(s.counters.source_inputs == 2 && s.counters.barriers == 1 &&
          s.counters.withdrawal_events == 1);
    CHECK(s.pending_barrier && s.restart_needed && s.last_barrier.barrier == rd::Barrier::snapshot);
    CHECK(s.last_step.account_status != Status::ok && !s.last_step.valid_inputs &&
          s.counters.account_refusals == 0);
    CHECK(s.context.account_sequence == f->engine->sequence() &&
          s.context.account_digest == f->engine->digest());
}
void flow() {
    auto f = diagnostic_fixture();
    diagnostic_warm(*f);
    auto s = diagnostics(*f);
    CHECK(s.counters.source_inputs == 7 && s.counters.steps == 4 && s.counters.samples == 2);
    CHECK(s.counters.restart_attempts == 1 && s.counters.successful_restarts == 1 &&
          s.counters.warming_steps == 2);
    CHECK(s.counters.accepted_estimates == 1 && s.counters.withdrawal_events == 3 &&
          s.counters.account_refusals == 0);
    CHECK(s.context.publication_version == 1 && s.estimate.status == Status::ok &&
          s.current_incidents == 0);
    const auto until = s.estimate.inputs.valid_until;
    CHECK(f->risk().source_status == Status::duplicate);
    s = diagnostics(*f);
    CHECK(s.counters.fresh_duplicates == 1 && s.counters.accepted_estimates == 1 &&
          !s.last_step.emitted_update);
    CHECK(s.last_step.proposed_version == 0 && s.estimate.inputs.valid_until == until);
    CHECK(s.recorded_incidents & rd::warming);
}
void failure() {
    auto f = diagnostic_fixture();
    diagnostic_warm(*f);
    CHECK(f->next(false).source_status == Status::unavailable);
    auto s = diagnostics(*f);
    CHECK(s.estimate.reason == risk_estimator::Reason::broken_stream && s.restart_needed &&
          !s.pending_barrier);
    CHECK(s.counters.failed_ingestions == 1 && s.counters.account_refusals == 0);
    CHECK(s.last_fault.ingest == Status::unavailable &&
          s.last_step.account_status == Status::invalid);
    CHECK(s.current_incidents & rd::broken_stream);
    CHECK(f->risk(true).source_status == Status::unavailable);
    CHECK(f->next().source_status == Status::unavailable);
    CHECK(f->next().source_status == Status::ok);
    s = diagnostics(*f);
    CHECK(!s.restart_needed && s.current_incidents == 0 && s.context.publication_version == 2);
    CHECK(s.last_fault.defined && s.recorded_incidents & rd::broken_stream);
}
void expiry() {
    auto f = diagnostic_fixture();
    diagnostic_warm(*f);
    const auto end = diagnostics(*f).estimate_deadline;
    SourceInput i{};
    i.kind = SourceKind::timer;
    i.available = end;
    (void)f->append(i);
    CHECK(diagnostics(*f).estimate.status == Status::ok &&
          diagnostics(*f).counters.expiry_transitions == 0);
    i.available.value++;
    (void)f->append(i);
    auto s = diagnostics(*f);
    CHECK(s.estimate.status == Status::stale && s.counters.expiry_transitions == 1 &&
          !s.restart_needed);
    CHECK(s.current_incidents & rd::expired);
    CHECK(s.last_expiry.available.value == end.value + 1 && s.last_expiry_deadline == end);
    i.available.value++;
    (void)f->append(i);
    CHECK(diagnostics(*f).counters.expiry_transitions == 1);
}
void zero_output() {
    auto f = diagnostic_fixture();
    diagnostic_warm(*f);
    const auto before = diagnostics(*f);
    SourceInput i{};
    i.kind = SourceKind::batch;
    i.count = 1;
    i.publish = false;
    i.available = {before.estimate_deadline.value + 1};
    i.events[0] = f->owner->replace(true, 9999, 1000, {i.available.value - 105});
    const auto out = f->append(i);
    CHECK(out.outputs == 0 && out.source_status == Status::ok);
    const auto s = diagnostics(*f);
    CHECK(s.context.account_time == before.context.account_time &&
          s.context.account_sequence == before.context.account_sequence);
    CHECK(s.context.asof == i.available &&
          s.context.account_digest == before.context.account_digest);
    CHECK(s.estimate.status == Status::stale && s.context.account_model_status == Status::ok &&
          s.counters.expiry_transitions == 1);
}
void limits() {
    auto f = diagnostic_fixture(false, false, true);
    CHECK(f->risk(true).source_status == Status::unavailable);
    CHECK(f->next().source_status == Status::unavailable);
    CHECK(f->next().source_status == Status::infeasible);
    auto s = diagnostics(*f);
    CHECK(s.last_step.ingest == Status::ok &&
          s.estimate.reason == risk_estimator::Reason::sigma_above_ceiling);
    CHECK(s.last_step.raw_sigma.value > 1 && s.counters.estimate_failures == 1 &&
          !s.restart_needed);
    CHECK(s.current_incidents & rd::sigma_rejected);
    for (unsigned n = 0; n < 4; ++n) {
        diagnostic_constant(*f, 9998);
        (void)f->risk();
    }
    s = diagnostics(*f);
    CHECK(s.estimate.status == Status::ok && s.counters.accepted_estimates == 1);
    CHECK(!(s.current_incidents & rd::sigma_rejected) && s.recorded_incidents & rd::sigma_rejected);
}
void refusal() {
    auto f = diagnostic_fixture();
    diagnostic_warm(*f);
    for (unsigned n = 1; n < 1024; ++n)
        CHECK(f->next().source_status == Status::ok);
    CHECK(f->next().source_status == Status::capacity);
    auto s = diagnostics(*f);
    CHECK(s.estimate.status == Status::ok && s.last_step.ingest == Status::ok &&
          s.last_step.account_status == Status::capacity);
    CHECK(s.pending_refusal && s.counters.accepted_estimates == 1024 &&
          s.counters.account_refusals == 1);
    CHECK(s.context.history_exhausted && s.current_incidents & rd::account_refused);
    const auto refusal_source = s.last_refusal.input.source_sequence;
    CHECK(f->risk().source_status == Status::duplicate);
    s = diagnostics(*f);
    CHECK(s.pending_refusal && s.last_refusal.input.source_sequence == refusal_source &&
          s.context.account_model_status != Status::ok);
}
void barriers() {
    auto f = diagnostic_fixture(true);
    diagnostic_warm(*f);
    auto bad = f->inputs.back();
    bad.sequence = 0;
    bad.available.value++;
    bad.clock.revision++;
    CHECK(f->append(bad).source_status == Status::incompatible);
    const auto s = diagnostics(*f);
    CHECK(s.pending_barrier && s.last_barrier.barrier == rd::Barrier::service &&
          s.last_barrier.cause == Status::incompatible);
    CHECK(s.current_incidents & rd::service_blocked);
    CHECK(s.counters.account_refusals == 0 && s.counters.barriers == 3); // boot + snapshot + denial
}
void readonly() {
    auto f = diagnostic_fixture();
    diagnostic_warm(*f);
    const auto digest = f->engine->digest();
    const auto before = diagnostics(*f);
    for (unsigned n = 0; n < 256; ++n)
        CHECK(rd::equal(before, diagnostics(*f)));
    CHECK(f->engine->digest() == digest);
    auto changed = before;
    changed.counters.samples++;
    CHECK(!rd::equal(before, changed));
    changed = before;
    changed.last_fault.input.source_sequence++;
    CHECK(!rd::equal(before, changed));
    changed = before;
    changed.last_refusal.input.source_sequence++;
    CHECK(!rd::equal(before, changed));
    changed = before;
    changed.last_expiry_deadline.value++;
    CHECK(!rd::equal(before, changed));
    changed = before;
    changed.estimate.squared_lo++;
    CHECK(!rd::equal(before, changed));
    std::uint64_t counter = UINT64_MAX - 1;
    bool saturated = false;
    rd::increment(counter, saturated);
    CHECK(counter == UINT64_MAX && !saturated);
    rd::increment(counter, saturated);
    CHECK(counter == UINT64_MAX && saturated);
}
void partial() {
    auto f = diagnostic_fixture();
    diagnostic_warm(*f);
    SourceInput i{};
    i.kind = SourceKind::risk_restart;
    i.available = {f->quote_time.value + 2};
    i.sequence = f->inputs.size() + 1;
    bool threw = false;
    try {
        (void)f->runtime->apply(
            i, [&]() -> const SessionEngine& { return *f->engine; },
            [&](const Event& e) -> EventOutcome {
                (void)f->engine->apply(e);
                throw std::runtime_error("injected post-commit failure");
            });
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
    const auto s = diagnostics(*f);
    CHECK(s.in_progress && s.current_incidents & rd::incomplete &&
          s.unfinished_input.source_sequence == i.sequence);
    CHECK(s.counters.source_inputs == f->inputs.size());
}
void poison(const std::filesystem::path& root) {
    const auto dir = root / ("poison-" + std::to_string(getpid()));
    std::filesystem::create_directories(dir);
    auto f = diagnostic_fixture();
    diagnostic_warm(*f);
    auto run =
        DurableRecordedRuntime::create(dir / "source.journal", dir / "account.journal", f->config);
    for (const auto& i : f->inputs)
        (void)run->append(i);
    const auto before = run->recorded_risk_producer_state();
    auto bad = f->inputs.back();
    bad.sequence = run->input_sequence() + 2;
    bad.available.value++;
    bool rejected = false;
    try {
        (void)run->append(bad);
    } catch (const JournalError&) {
        rejected = true;
    }
    CHECK(rejected);
    const auto failed = run->risk_producer_state();
    CHECK(failed.context.poisoned && (failed.current_incidents & rd::incomplete));
    CHECK(!failed.in_progress && failed.counters == before.counters);
    CHECK(rd::equal(before, run->recorded_risk_producer_state()));
    run.reset();
    run = DurableRecordedRuntime::open(dir / "source.journal", dir / "account.journal");
    CHECK(rd::equal(before, run->recorded_risk_producer_state()) &&
          !run->risk_producer_state().context.poisoned);
}
void native(const std::filesystem::path& root) {
    const auto dir = root / ("native-" + std::to_string(getpid()));
    std::filesystem::create_directories(dir);
    auto c = producer_config(true);
    c.account.risk_control.history = RiskHistoryPolicy::rolling_window;
    c.risk_producer.estimator.sigma_floor = {1'000'000};
    c.risk_producer.estimator.ttl = {20'000'000};
    auto owner = std::make_unique<NativeFixture>(native_bridge_config().source,
                                                 service_local({1'000'000'000}));
    auto runtime =
        DurableRecordedRuntime::create(dir / "source.journal", dir / "account.journal", c);
    const auto initial = owner->latest();
    auto i = service_command(*runtime, ServiceKind::boot, {initial.value - 1000});
    CHECK(runtime->append(i).source_status == Status::ok);
    i = service_command(*runtime, ServiceKind::calibration, {initial.value - 900});
    i.service.calibration = service_calibration(1);
    CHECK(runtime->append(i).source_status == Status::ok);
    i = {};
    i.kind = SourceKind::snapshot;
    i.available = {initial.value + 205};
    i.observed = initial;
    CHECK(owner->snapshot(i.snapshot));
    service_envelope(i);
    CHECK(runtime->append(i).source_status == Status::ok);
    i = service_command(*runtime, ServiceKind::resume, i.available);
    CHECK(runtime->append(i).source_status == Status::ok);
    Time last{};
    const auto batch = [&](std::size_t n) {
        const auto t = service_local({1'000'000'000 + n * 1'000'000});
        last = {t.value + 205};
        SourceInput b{};
        b.kind = SourceKind::batch;
        b.publish = true;
        b.available = last;
        if (n == 0) {
            b.count = 1;
            b.events[0] = owner->consume();
        } else {
            b.count = 2;
            const auto offset = static_cast<std::int64_t>((n / 100) % 5);
            b.events[0] = owner->replace(true, 9999 + offset, 1000, t);
            b.events[1] = owner->replace(false, 10001 + offset, 100, {t.value + 1});
        }
        service_envelope(b);
        CHECK(runtime->append(b).source_status == Status::ok);
    };
    const auto risk = [&](bool reset, Time available, bool complete = true) {
        SourceInput u{};
        u.kind = reset ? SourceKind::risk_restart : SourceKind::risk_sample;
        u.available = available;
        u.risk_interval_begin = {last.value - 1'000'000};
        u.risk_interval_volume = {10};
        u.risk_volume_complete = complete;
        service_envelope(u);
        return runtime->append(u);
    };
    for (std::size_t n = 0; n < macro_scale_bridge::kWarmupTicks; ++n) {
        batch(n);
        if (n >= macro_scale_bridge::kWarmupTicks - 13 &&
            n <= macro_scale_bridge::kWarmupTicks - 11) {
            const auto status =
                risk(n == macro_scale_bridge::kWarmupTicks - 13, last).source_status;
            CHECK(status ==
                  (n < macro_scale_bridge::kWarmupTicks - 11 ? Status::unavailable : Status::ok));
        }
    }
    auto s = runtime->risk_producer_state();
    CHECK(s.counters.accepted_estimates == 1);
    const auto quantity = runtime->engine().last_outcome().suggested_delta;
    CHECK(quantity.value > 0 && quantity.value <= 2);
    i = {};
    i.kind = SourceKind::action;
    i.available = {last.value + 1};
    i.action.kind = EventKind::submit;
    i.action.order = {1,
                      runtime->engine().last_outcome().decision.id,
                      c.account.identity,
                      Side::buy,
                      quantity,
                      i.available,
                      0};
    service_envelope(i);
    CHECK(runtime->append(i).source_status == Status::ok);
    const auto command = dispatch_command(runtime->engine(), DispatchKind::order, 1);
    CHECK(command);
    i = {};
    i.kind = SourceKind::dispatch;
    i.available = {last.value + 2};
    i.dispatch.id = 1;
    i.dispatch.authority = 12;
    i.dispatch.boot = 1;
    i.dispatch.kind = DispatchKind::order;
    i.dispatch.reference = 1;
    i.dispatch.payload_hash = command.value.payload_hash;
    i.dispatch.account_sequence = runtime->engine().sequence();
    i.dispatch.account_digest = runtime->engine().digest();
    CHECK(runtime->append(i).source_status == Status::ok);
    CHECK(risk(true, {last.value + 3}).source_status == Status::unavailable);
    for (std::size_t n = macro_scale_bridge::kWarmupTicks;
         n < macro_scale_bridge::kWarmupTicks + 1030; ++n) {
        batch(n);
        const auto status = risk(false, last).source_status;
        CHECK(status == (n == macro_scale_bridge::kWarmupTicks ? Status::unavailable : Status::ok));
    }
    s = runtime->risk_producer_state();
    CHECK(s.counters.accepted_estimates == 1030 && s.context.publication_version == 1030);
    CHECK(s.context.history_oldest == 7 && !s.context.history_exhausted &&
          s.counters.account_refusals == 0);
    batch(macro_scale_bridge::kWarmupTicks + 1030);
    CHECK(risk(false, last, false).source_status == Status::unavailable);
    s = runtime->recorded_risk_producer_state();
    CHECK(s.last_fault.ingest == Status::unavailable && s.current_incidents & rd::broken_stream);
    CHECK(runtime->engine().account().pending_buy == quantity &&
          runtime->engine().transmission_status(1, last) != Status::ok);
    std::ofstream before(dir / "before.csv");
    diagnostic_row(before, s, true);
    diagnostic_row(before, s);
    before.close();
    runtime.reset();
    runtime = DurableRecordedRuntime::open(dir / "source.journal", dir / "account.journal");
    CHECK(rd::equal(s, runtime->recorded_risk_producer_state()));
    CHECK(runtime->risk_producer_state().context.requires_boot);
    CHECK(runtime->risk_producer_state().counters == s.counters);
    i = service_command(*runtime, ServiceKind::boot, {last.value + 1}, 2);
    CHECK(runtime->append(i).source_status == Status::ok);
    const auto after = runtime->risk_producer_state();
    CHECK(!after.context.requires_boot && after.pending_barrier);
    CHECK(after.last_barrier.barrier == rd::Barrier::boot &&
          after.context.publication_version == 1030);
    CHECK(after.counters.barriers == s.counters.barriers + 1 &&
          runtime->engine().account().pending_buy == quantity);
    std::ofstream final(dir / "after.csv");
    diagnostic_row(final, after, true);
    diagnostic_row(final, after);
    std::cout << "journals=" << dir.string() << '\n';
}
void recovery(const std::filesystem::path& dir, const char* executable) {
    std::filesystem::create_directories(dir);
    auto f = diagnostic_fixture(true, true);
    diagnostic_warm(*f);
    CHECK(f->next(false).source_status == Status::unavailable);
    auto r =
        DurableRecordedRuntime::create(dir / "source.journal", dir / "account.journal", f->config);
    for (const auto& i : f->inputs)
        (void)r->append(i);
    const auto expected = diagnostics(*f);
    CHECK(rd::equal(expected, r->recorded_risk_producer_state()));
    std::ofstream csv(dir / "expected.csv");
    diagnostic_row(csv, expected, true);
    diagnostic_row(csv, expected);
    csv.close();
    r.reset();
    for (std::size_t prefix = 0; prefix <= f->events.size(); ++prefix) {
        const auto account = dir / ("prefix-" + std::to_string(prefix) + ".journal");
        {
            auto j = DurableSession::create(account, f->config.account);
            for (std::size_t n = 0; n < prefix; ++n)
                CHECK(j->append(f->events[n]).committed);
        }
        auto repaired = DurableRecordedRuntime::open(dir / "source.journal", account);
        CHECK(rd::equal(expected, repaired->recorded_risk_producer_state()));
    }
    const auto pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) {
        execl(executable, executable, "cold", (dir / "source.journal").c_str(),
              (dir / "cold.account").c_str(), (dir / "expected.csv").c_str(),
              static_cast<char*>(nullptr));
        _exit(127);
    }
    int status{};
    CHECK(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    r = DurableRecordedRuntime::open(dir / "source.journal", dir / "account.journal");
    CHECK(rd::equal(expected, r->recorded_risk_producer_state()));
    const auto operational = r->risk_producer_state();
    CHECK(operational.context.requires_boot);
    CHECK(operational.current_incidents & rd::boot_required);
    CHECK(operational.counters == expected.counters &&
          operational.recorded_incidents == expected.recorded_incidents);
    std::cout << "journals=" << dir.string() << '\n';
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc < 2)
            return 2;
        const std::string group = argv[1];
        if (group == "cold" && argc == 5) {
            auto r = DurableRecordedRuntime::open(argv[2], argv[3]);
            std::ostringstream output;
            diagnostic_row(output, r->recorded_risk_producer_state(), true);
            diagnostic_row(output, r->recorded_risk_producer_state());
            std::ifstream file(argv[4]);
            const std::string expected((std::istreambuf_iterator<char>(file)), {});
            CHECK(output.str() == expected);
            return 0;
        }
        if (group == "contract")
            contract();
        else if (group == "flow")
            flow();
        else if (group == "failure")
            failure();
        else if (group == "expiry")
            expiry();
        else if (group == "zero_output")
            zero_output();
        else if (group == "limits")
            limits();
        else if (group == "refusal")
            refusal();
        else if (group == "barriers")
            barriers();
        else if (group == "readonly")
            readonly();
        else if (group == "partial")
            partial();
        else if (group == "poison" && argc == 3)
            poison(argv[2]);
        else if (group == "native" && argc == 3)
            native(argv[2]);
        else if (group == "recovery" && argc == 3)
            recovery(std::filesystem::path(argv[2]) / std::to_string(getpid()), argv[0]);
        else
            return 2;
        std::cout << "checks=" << checks << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
