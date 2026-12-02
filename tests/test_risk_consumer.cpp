#include "../scenarios/consumer_fixture.hpp"
#include <iostream>
#include <sys/wait.h>
#include <unistd.h>
using namespace research;
using namespace research::qualification;
namespace rc = research::risk_consumer;
namespace {
unsigned checks{};
std::string read_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in)
        throw std::runtime_error("read");
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
rc::Frame good() {
    RiskDriver d(state_config(false));
    state_seed(d, 0, false);
    return consumer_frame(d.core(), {d.time + 1});
}
void contract() {
    auto f = good();
    const auto p = rc::prepare(f, {1, {1}});
    CHECK(p.status == Status::ok && p.reason == rc::Reason::ready && p.quantity.value == 1);
    CHECK(rc::validate(f, p).status == Status::ok);
    CHECK(rc::prepare(f, {0, {1}}).reason == rc::Reason::malformed);
    CHECK(rc::prepare(f, {1, {0}}).reason == rc::Reason::malformed);
    CHECK(rc::prepare(f, {1, {max_policy_quantity + 1}}).reason == rc::Reason::malformed);
    f.version = 2;
    CHECK(rc::prepare(f, {1}).reason == rc::Reason::unsupported);
    f = good();
    f.risk.supported = false;
    CHECK(rc::prepare(f, {1}).reason == rc::Reason::unsupported);
    f = good();
    f.risk.runtime_delta = {};
    CHECK(rc::prepare(f, {1}).reason == rc::Reason::no_action);
}
void coherence() {
    const auto initial = good();
    for (unsigned n = 0; n < 7; ++n) {
        auto f = initial;
        switch (n) {
        case 0:
            ++f.context.stamp.identity.generation;
            break;
        case 1:
            ++f.context.stamp.account_sequence;
            break;
        case 2:
            ++f.context.stamp.account_digest;
            break;
        case 3:
            ++f.context.stamp.account_time.value;
            break;
        case 4:
            ++f.context.stamp.decision;
            break;
        case 5:
            ++f.context.stamp.publication;
            break;
        default:
            ++f.context.stamp.native;
            break;
        }
        CHECK(rc::prepare(f, {1}).reason == rc::Reason::incoherent);
    }
    auto f = initial;
    f.context.poisoned = true;
    CHECK(rc::prepare(f, {1}).reason == rc::Reason::unfinished);
    f = initial;
    f.context.requires_boot = true;
    CHECK(rc::prepare(f, {1}).reason == rc::Reason::boot);
    f = initial;
    f.context.market_ready = false;
    CHECK(rc::prepare(f, {1}).reason == rc::Reason::market);
    f = initial;
    f.context.service_required = true;
    CHECK(rc::prepare(f, {1}).reason == rc::Reason::service);
}
rc::Frame monitored() {
    auto f = good();
    f.context.producer_enabled = true;
    auto& d = f.diagnostics;
    d.status = Status::ok;
    d.context.account_sequence = f.risk.sequence;
    d.context.account_digest = f.risk.digest;
    d.context.account_time = f.risk.asof;
    d.context.publication_version = f.risk.publication_version;
    d.last_source.defined = true;
    d.last_source.input.source_sequence = f.context.stamp.source_sequence;
    d.last_source.input.available = f.context.stamp.source_time;
    d.estimate.status = Status::ok;
    d.estimate.inputs = f.risk.inputs;
    return f;
}
void diagnostics() {
    const auto initial = monitored();
    CHECK(rc::prepare(initial, {1}).reason == rc::Reason::ready);
    auto f = initial;
    f.diagnostics.recorded_incidents = UINT64_MAX;
    CHECK(rc::prepare(f, {1}).reason == rc::Reason::ready);
    f = initial;
    f.diagnostics.context.history_exhausted = true;
    CHECK(rc::prepare(f, {1}).reason == rc::Reason::ready);
    f = initial;
    ++f.diagnostics.last_source.input.source_sequence;
    CHECK(rc::prepare(f, {1}).reason == rc::Reason::incoherent);
    f = initial;
    f.diagnostics.in_progress = true;
    CHECK(rc::prepare(f, {1}).reason == rc::Reason::unfinished);
    f = initial;
    f.diagnostics.context.requires_boot = true;
    CHECK(rc::prepare(f, {1}).reason == rc::Reason::boot);
    for (unsigned n = 0; n < 5; ++n) {
        f = initial;
        switch (n) {
        case 0:
            f.diagnostics.restart_needed = true;
            break;
        case 1:
            f.diagnostics.pending_barrier = true;
            break;
        case 2:
            f.diagnostics.pending_refusal = true;
            break;
        case 3:
            f.diagnostics.estimate.status = Status::stale;
            break;
        default:
            ++f.diagnostics.estimate.inputs.version;
            break;
        }
        CHECK(rc::prepare(f, {1}).reason == rc::Reason::producer);
    }
}
void bounds() {
    auto f = good();
    f.risk.runtime_delta = {INT64_MIN};
    CHECK(rc::prepare(f, {1}).reason == rc::Reason::malformed);
    f = good();
    f.risk.native_required = true;
    f.risk.native_remaining = {INT64_MIN};
    CHECK(rc::prepare(f, {1}).reason == rc::Reason::malformed);
    f = good();
    f.risk.constraint_child = {0};
    CHECK(rc::prepare(f, {1}).reason == rc::Reason::constraints);
    f = good();
    f.context.permission.may_increase = f.context.permission.may_reduce = false;
    CHECK(rc::prepare(f, {1}).reason == rc::Reason::permission);
    f = good();
    f.risk.fault = Status::conflict;
    CHECK(rc::prepare(f, {1}).reason == rc::Reason::model);
    f = good();
    f.risk.cost_status = Status::stale;
    CHECK(rc::prepare(f, {1}).reason == rc::Reason::costs);
}
void deadlines() {
    const auto initial = good();
    for (unsigned n = 0; n < 6; ++n) {
        auto f = initial;
        const auto until = f.context.now.value + 1;
        switch (n) {
        case 0:
            f.risk.model_until = {until};
            break;
        case 1:
            f.risk.decision_until = {until};
            break;
        case 2:
            f.risk.costs.valid_until = {until};
            break;
        case 3:
            f.context.increase_until = {until};
            break;
        case 4:
            f.context.service_until = {until};
            break;
        default:
            f = monitored();
            f.diagnostics.estimate.inputs.valid_until = {until};
            f.risk.inputs.valid_until = {until};
            break;
        }
        auto p = rc::prepare(f, {1});
        CHECK(p.reason == rc::Reason::ready && p.valid_until.value == until);
        f.context.now = {until};
        CHECK(rc::validate(f, p).status == Status::ok);
        f.context.now.value++;
        CHECK(rc::validate(f, p).reason == rc::Reason::expired);
    }
    auto f = initial;
    const auto p = rc::prepare(f, {1});
    f.context.now.value = p.made_at.value - 1;
    CHECK(rc::validate(f, p).reason == rc::Reason::clock);
}
void tamper() {
    auto f = good();
    const auto original = rc::prepare(f, {1});
    for (unsigned n = 0; n < 11; ++n) {
        auto p = original;
        switch (n) {
        case 0:
            ++p.stamp.source_sequence;
            break;
        case 1:
            ++p.stamp.account_digest;
            break;
        case 2:
            ++p.stamp.boot;
            break;
        case 3:
            ++p.stamp.calibration;
            break;
        case 4:
            ++p.quantity.value;
            break;
        case 5:
            p.side = Side::sell;
            break;
        case 6:
            ++p.valid_until.value;
            break;
        case 7:
            ++p.runtime_delta.value;
            break;
        case 8:
            ++p.risk_incidents;
            break;
        case 9:
            ++p.producer_incidents;
            break;
        default:
            --p.valid_until.value;
            break;
        }
        CHECK(rc::validate(f, p).status != Status::ok);
    }
    ++f.context.stamp.source_sequence;
    CHECK(rc::validate(f, original).reason == rc::Reason::changed);
}
void matrix() {
    unsigned ready{}, n{};
    for_each_state([&](unsigned, std::int64_t q, bool paced, std::int64_t sigma,
                       std::int64_t volume, bool pending, std::uint64_t offset) {
        RiskDriver d(state_config(paced));
        state_seed(d, q, pending);
        state_update(d, sigma, volume);
        if (offset) {
            d.time += offset - 1;
            d.fact(EventKind::timer, 0);
        }
        const auto digest = d.core().digest();
        auto f = consumer_frame(d.core(), {d.time + 1});
        const auto p = rc::prepare(f, {10, {1}});
        CHECK(d.core().digest() == digest);
        if (p.reason == rc::Reason::ready) {
            CHECK(p.status == Status::ok && p.quantity.value == 1 &&
                  rc::validate(f, p).status == Status::ok);
            const auto cash = d.core().account().cash;
            const auto position = d.core().account().position;
            d.submit(10, p.side == Side::buy ? p.quantity.value : -p.quantity.value);
            CHECK(d.core().account().cash == cash && d.core().account().position == position);
            ++ready;
        } else
            CHECK(p.quantity.value == 0);
        ++n;
    });
    CHECK(n == state_profile_count && ready > 0);
    std::cout << "profiles=" << n << " ready=" << ready << '\n';
}
void native(const std::filesystem::path& root, bool paced, const char* executable) {
    const auto dir = root / (std::string(paced ? "paced-" : "native-") + std::to_string(getpid()));
    ConsumerNative w(dir, paced);
    auto& run = *w.runtime;
    RiskConsumer consumer(run);
    const auto now = Time{w.last.value + 1};
    auto p = consumer.prepare({1, {1}}, now);
    CHECK(p.status == Status::ok && p.reason == rc::Reason::ready && p.quantity.value == 1);
    CHECK(run.risk_producer_state().recorded_incidents !=
          0); // Old warming incidents do not veto recovery.
    auto seq = run.input_sequence();
    auto digest = run.engine().digest();
    auto receipt = consumer.reserve(p, now, w.clock(now), [] { return Status::unavailable; });
    CHECK(!receipt.committed && receipt.reason == rc::Reason::guard);
    auto bad = w.clock(now);
    ++bad.boot;
    receipt = consumer.reserve(p, now, bad, [] { return Status::ok; });
    CHECK(!receipt.committed && receipt.reason == rc::Reason::clock);
    auto altered = p;
    ++altered.quantity.value;
    CHECK(!consumer.reserve(altered, now, w.clock(now), [] { return Status::ok; }).committed);
    CHECK(run.input_sequence() == seq && run.engine().digest() == digest);
    for (unsigned n = 0; n < 6; ++n) {
        auto clock = w.clock(now);
        switch (n) {
        case 0:
            ++clock.revision;
            break;
        case 1:
            ++clock.source_domain;
            break;
        case 2:
            clock.count = 1;
            break;
        case 3:
            ++clock.received.value;
            break;
        case 4:
            clock.received = {run.service().fence.value};
            break;
        default:
            clock.received.value -= w.config.service.clocks.maximum_availability_age.value + 1;
            break;
        }
        const auto rejected = consumer.reserve(p, now, clock, [] { return Status::ok; });
        CHECK(!rejected.committed && rejected.reason == rc::Reason::clock);
    }
    CHECK(!consumer
               .reserve(p, {p.valid_until.value + 1}, w.clock({p.valid_until.value + 1}),
                        [] { return Status::ok; })
               .committed);
    CHECK(run.input_sequence() == seq && run.engine().digest() == digest);
    SourceInput noop{};
    noop.kind = SourceKind::clocked_action;
    noop.action.kind = EventKind::timer;
    noop.available = now;
    noop.clock = w.clock(now);
    const auto account_sequence = run.engine().sequence();
    CHECK(run.append(noop).outputs == 1 && run.engine().sequence() == account_sequence + 1);
    receipt = consumer.reserve(p, now, w.clock(now), [] { return Status::ok; });
    CHECK(!receipt.committed && receipt.reason == rc::Reason::changed &&
          run.input_sequence() == seq + 1);
    p = consumer.prepare({1, {1}}, now);
    CHECK(p.reason == rc::Reason::ready);
    receipt = consumer.reserve(p, now, w.clock(now), [&] {
        (void)run.append(noop);
        return Status::ok;
    });
    CHECK(!receipt.committed && receipt.reason == rc::Reason::changed &&
          run.input_sequence() == seq + 2);
    seq = run.input_sequence();
    digest = run.engine().digest();
    p = consumer.prepare({1, {1}}, now);
    CHECK(p.reason == rc::Reason::ready);
    std::ofstream trace(dir / "intents.csv");
    consumer_row(trace, 1, consumer.frame(now), p, true);
    consumer_row(trace, 1, consumer.frame(now), p);
    trace.close();
    const auto cash = run.engine().account().cash;
    const auto quota = run.engine().risk_state().quota_used;
    receipt = consumer.reserve(p, now, w.clock(now), [] { return Status::ok; });
    CHECK(receipt.committed && receipt.reserved && receipt.status == Status::ok &&
          receipt.reason == rc::Reason::ready);
    CHECK(receipt.source_sequence == seq + 1 && run.engine().account().position.value == 0 &&
          run.engine().account().cash == cash && run.engine().account().pending_buy.value == 1);
    CHECK(run.engine().risk_state().quota_used.value == quota.value + 1);
    const auto reserved_seq = run.input_sequence();
    const auto reserved_digest = run.engine().digest();
    CHECK(!consumer.reserve(p, now, w.clock(now), [] { return Status::ok; }).committed);
    CHECK(run.input_sequence() == reserved_seq && run.engine().digest() == reserved_digest);
    CHECK(consumer.prepare({1, {1}}, now).reason == rc::Reason::duplicate_id);
    if (paced)
        CHECK(run.engine().risk_state().pacing.available.value == 0);
    OutboxDispatcher dispatcher(run);
    Time clock{now.value};
    unsigned calls{};
    const auto dispatched = dispatcher.send(
        DispatchKind::order, 1, [&] { return Time{++clock.value}; },
        [](DispatchKind) { return Status::ok; },
        [&](const DispatchCommand& command) {
            ++calls;
            CHECK(command.order.quantity.value == 1 && command.tif == DispatchTif::ioc);
            return TransportResult{Handoff::handed_off, clock};
        });
    CHECK(dispatched.status == Status::ok && dispatched.called && calls == 1);
    CHECK(run.engine().account().position.value == 0 && run.engine().account().cash == cash);
    SourceInput fact{};
    fact.kind = SourceKind::action;
    fact.available = {clock.value + 1};
    fact.action.kind = EventKind::fill;
    fact.action.fill = {
        1, 1, w.config.account.identity, {1}, {100020000}, {1000}, clock, fact.available};
    service_envelope(fact);
    CHECK(run.append(fact).source_status == Status::ok);
    CHECK(run.engine().account().position.value == 1 &&
          run.engine().account().pending_buy.value == 0);
    CHECK(run.engine().account().cash.value == cash.value - 100021000 &&
          run.engine().account().fees.value == 1000);
    // A valid native batch may advance source state without any account event.
    const auto before = run.engine().sequence();
    const auto stale = consumer.prepare({2, {1}}, fact.available);
    w.batch(macro_scale_bridge::kWarmupTicks, false);
    CHECK(run.engine().sequence() == before && !run.control_market_ready());
    CHECK(rc::validate(consumer.frame(w.last), stale).reason == rc::Reason::changed ||
          stale.reason != rc::Reason::ready);
    CHECK(consumer.prepare({2, {1}}, w.last).reason == rc::Reason::market);
    fact.action = {};
    fact.action.kind = EventKind::timer;
    fact.available = {w.last.value + 1};
    service_envelope(fact);
    CHECK(run.append(fact).source_status == Status::ok);
    CHECK(!run.control_market_ready() &&
          consumer.prepare({2, {1}}, fact.available).reason == rc::Reason::market);
    const auto finaldigest = run.engine().digest();
    w.runtime.reset();
    auto cold = DurableRecordedRuntime::open(dir / "source.journal", dir / "account.journal");
    CHECK(cold->engine().digest() == finaldigest && cold->requires_boot() &&
          !cold->control_market_ready());
    RiskConsumer recovered(*cold);
    CHECK(recovered.prepare({2, {1}}, fact.available).reason == rc::Reason::boot);
    cold.reset();
    const auto pid = fork();
    CHECK(pid >= 0);
    if (!pid) {
        execl(executable, executable, "read", (dir / "source.journal").c_str(),
              (dir / "process.account").c_str(), static_cast<char*>(nullptr));
        _exit(127);
    }
    int code{};
    CHECK(waitpid(pid, &code, 0) == pid && WIFEXITED(code) && WEXITSTATUS(code) == 0);
    CHECK(read_file(dir / "account.journal") == read_file(dir / "process.account"));
    cold = DurableRecordedRuntime::open(dir / "source.journal", dir / "account.journal");
    RiskConsumer poisoned(*cold);
    auto invalid = service_command(*cold, ServiceKind::boot, cold->source_time(), 2);
    invalid.sequence = cold->input_sequence() + 2;
    invalid.available = cold->source_time();
    bool threw{};
    try {
        (void)cold->append(invalid);
    } catch (const JournalError&) {
        threw = true;
    }
    CHECK(threw && cold->poisoned() &&
          poisoned.prepare({2, {1}}, invalid.available).reason == rc::Reason::unfinished);
    cold.reset();
    std::cout << "journals=" << dir.string() << '\n';
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc == 4 && std::string_view(argv[1]) == "read") {
            auto r = DurableRecordedRuntime::open(argv[2], argv[3]);
            RiskConsumer consumer(*r);
            CHECK(r->requires_boot() && r->engine().account().position.value == 1 &&
                  r->engine().account().pending_buy.value == 0);
            CHECK(consumer.prepare({2, {1}}, r->source_time()).reason == rc::Reason::boot);
        } else if (argc >= 2) {
            const std::string_view group = argv[1];
            if (group == "contract")
                contract();
            else if (group == "coherence")
                coherence();
            else if (group == "diagnostics")
                diagnostics();
            else if (group == "bounds")
                bounds();
            else if (group == "deadlines")
                deadlines();
            else if (group == "tamper")
                tamper();
            else if (group == "matrix")
                matrix();
            else if (argc == 3 && (group == "native" || group == "paced"))
                native(argv[2], group == "paced", argv[0]);
            else
                throw std::runtime_error("group path");
        } else
            throw std::runtime_error("group");
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
