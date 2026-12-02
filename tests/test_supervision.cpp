#include "research/wakeup.hpp"
#include <chrono>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
namespace {
using namespace research;
unsigned checks{};
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
struct Driver {
    std::unique_ptr<SessionEngine> core;
    explicit Driver(PipelineConfig c = {}) : core(std::make_unique<SessionEngine>(c)) {}
    EventOutcome event(Event e, Time t) {
        e.sequence = core->sequence() + 1;
        e.available = t;
        return core->apply(e);
    }
    EventOutcome market(Time t, std::uint64_t seq = 1, bool snapshot = true) {
        Event e{};
        e.kind = EventKind::observation;
        e.observation = {{{1, 1, 1}, seq, t, t, Quality::valid, snapshot},
                         {99'995'000},
                         {100'005'000},
                         {1000},
                         {100}};
        return event(e, t);
    }
    EventOutcome timer(Time t) {
        return event({}, t);
    }
    EventOutcome submit(Time t) {
        Event e{};
        e.kind = EventKind::submit;
        e.order = {1, core->last_outcome().decision.id, {1, 1, 1}, Side::buy, {2}, t};
        return event(e, t);
    }
};
PipelineConfig config() {
    PipelineConfig c{};
    c.forecast.imbalance_coefficient = .1;
    c.supervision = {{10}, {20}};
    c.forecast.ttl = {100};
    return c;
}
void clocks() {
    ClockReading r{10, 20, {1000}, {1500}, {1510}};
    ClockCalibration c{10, 20, 1, 450, {10}, {1400}, {2000}, true};
    ClockPolicy p{{20}, {60}, {10}, true};
    auto a = assess_clocks(r, c, p);
    CHECK(a.status == Status::ok && a.source_delay_known);
    CHECK(a.availability_age.value == 10 && a.source_delay_lower.value == 40 &&
          a.source_delay_upper.value == 60);
    p.maximum_source_delay = {59};
    CHECK(assess_clocks(r, c, p).status == Status::stale);
    p.maximum_source_delay = {60};
    c.synchronized = false;
    p.require_source_delay = false;
    a = assess_clocks(r, c, p);
    CHECK(a.status == Status::ok && !a.source_delay_known && a.source_delay_upper.value == 0);
    p.require_source_delay = true;
    CHECK(assess_clocks(r, c, p).status == Status::unavailable);
    c.synchronized = true;
    r.source_domain = 11;
    CHECK(assess_clocks(r, c, p).status == Status::incompatible);
    r.source_domain = 10;
    r.checked = {1499};
    CHECK(assess_clocks(r, c, p).status == Status::future);
    r.checked = {1521};
    CHECK(assess_clocks(r, c, p).status == Status::stale);
    r.checked = {1510};
    c.valid_until = {1509};
    CHECK(assess_clocks(r, c, p).status == Status::stale);
    c.valid_until = {2000};
    c.uncertainty = {11};
    CHECK(assess_clocks(r, c, p).status == Status::invalid);
    c.uncertainty = {10};
    c.offset_ns = 520;
    CHECK(assess_clocks(r, c, p).status == Status::future);
    c.offset_ns = 505;
    a = assess_clocks(r, c, p);
    CHECK(a.status == Status::ok && a.source_delay_lower.value == 0 &&
          a.source_delay_upper.value == 5);
    r.source = {0};
    c.offset_ns = -1;
    CHECK(assess_clocks(r, c, p).status == Status::overflow);
    r.source = {UINT64_MAX};
    c.offset_ns = 1;
    CHECK(assess_clocks(r, c, p).status == Status::overflow);
    c.revision = 0;
    CHECK(assess_clocks(r, c, p).status == Status::invalid);
    // Different clock origins never enter an unsigned subtraction.
    c = {10, 20, 1, 0, {0}, {0}, {UINT64_MAX}, false};
    r = {10, 20, {UINT64_MAX}, {3}, {4}};
    p.require_source_delay = false;
    CHECK(assess_clocks(r, c, p).status == Status::ok);
    // Enumerate bounded synchronization intervals independently.
    p = {{100}, {200}, {20}, true};
    c = {10, 20, 1, 0, {0}, {0}, {1000}, true};
    for (std::int64_t offset = -20; offset <= 20; ++offset)
        for (std::uint64_t u = 0; u <= 20; ++u) {
            r = {10, 20, {100}, {130}, {131}};
            c.offset_ns = offset;
            c.uncertainty = {u};
            a = assess_clocks(r, c, p);
            const auto low = 100 + offset - static_cast<std::int64_t>(u),
                       high = 100 + offset + static_cast<std::int64_t>(u);
            CHECK(a.status == (low > 130 ? Status::future : Status::ok));
            if (low <= 130)
                CHECK(a.source_delay_upper.value == static_cast<std::uint64_t>(130 - low) &&
                      a.source_delay_lower.value ==
                          static_cast<std::uint64_t>(high >= 130 ? 0 : 130 - high));
        }
}
void deadlines() {
    Driver d(config());
    CHECK(!d.core->next_wakeup());
    CHECK(d.market({100}).status == Status::ok);
    CHECK(d.core->next_wakeup().value.value == 111);
    CHECK(d.submit({101}).status == Status::ok);
    CHECK(d.timer({110}).generated_cancels == 0);
    CHECK(d.core->next_wakeup().value.value == 111);
    auto o = d.timer({111});
    CHECK(o.generated_cancels == 1 && o.permission.state == OperationalState::degraded);
    CHECK(o.account.pending_buy.value == 2);
    CHECK(d.core->next_wakeup().value.value == 121);
    CHECK(d.timer({121}).generated_cancels == 0);
    CHECK(d.core->next_wakeup().value.value == 201);
    CHECK(d.timer({201}).suggested_delta.value == 0);
    CHECK(!d.core->next_wakeup());
    auto c = config();
    c.supervision = {{1000}, {2000}};
    c.forecast.ttl = {5};
    Driver f(c);
    CHECK(f.market({100}).status == Status::ok);
    CHECK(f.submit({101}).status == Status::ok);
    CHECK(f.core->next_wakeup().value.value == 106);
    CHECK(f.timer({105}).generated_cancels == 0);
    CHECK(f.timer({106}).generated_cancels == 1);
    CHECK(f.core->last_outcome().suggested_delta.value == 0);
    // Exact inclusive TTL near UINT64_MAX; unrepresentable expiry is omitted.
    auto edge_config = config();
    edge_config.forecast.ttl = {5};
    Driver edge(edge_config);
    CHECK(edge.market({UINT64_MAX - 5}).status == Status::ok);
    CHECK(!edge.core->next_wakeup());
    Driver representable(edge_config);
    CHECK(representable.market({UINT64_MAX - 6}).status == Status::ok);
    CHECK(representable.core->next_wakeup().value.value == UINT64_MAX);
    CHECK(representable.timer({UINT64_MAX}).consumed);
    CHECK(!representable.core->next_wakeup());
    auto n = config();
    n.native_control = {true, 6, {10}, {100}};
    Driver native(n);
    CHECK(native.market({100}).status == Status::ok);
    Event vote{};
    vote.kind = EventKind::native_control;
    vote.native = {1, 6, n.identity, native.core->sequence(), 1, 1, {107}, {1}, Status::ok};
    CHECK(native.event(vote, {101}).status == Status::ok);
    CHECK(native.core->next_wakeup().value.value == 108);
    auto parent = config();
    parent.tracking.mode = Mode::parent_execution;
    parent.capital.enabled = true;
    parent.parent.source = 8;
    Driver p(parent);
    Event e{};
    e.kind = EventKind::parent_start;
    e.parent = {42, 8, parent.identity, Side::buy, {2}, {105}, false};
    CHECK(p.event(e, {99}).status == Status::ok);
    CHECK(p.market({100}).status == Status::ok);
    CHECK(p.core->next_wakeup().value.value == 105);
    CHECK(p.timer({105}).parent.phase == ParentPhase::expired);
}
void pump() {
    Driver d(config());
    CHECK(d.market({100}).status == Status::ok);
    CHECK(d.submit({101}).status == Status::ok);
    WakeupPump w({1000}, {101}, {100});
    unsigned emitted{};
    auto sink = [&](Time t) {
        ++emitted;
        CHECK(d.timer(t).consumed);
    };
    CHECK(w.next(*d.core).value.value == 111);
    CHECK(!w.poll({1009}, *d.core, sink).due);
    auto o = w.poll({1010}, *d.core, sink);
    CHECK(o.due && o.scheduled.value == 111 && o.now.value == 111 && o.lateness.value == 0);
    CHECK(emitted == 1 && d.core->last_outcome().generated_cancels == 1);
    CHECK(!w.poll({1010}, *d.core, sink).due);
    o = w.poll({1030}, *d.core, sink);
    CHECK(o.due && o.scheduled.value == 121 && o.lateness.value == 10);
    // Continuous input is admitted only after this poll, so it cannot starve a due timer.
    CHECK(d.market({132}, 2, false).status == Status::ok);
    CHECK(w.poll({1031}, *d.core, sink).status == Status::ok);
    MonotonicTimeline t({UINT64_MAX - 10}, {20});
    CHECK(t.sample({UINT64_MAX}).value.value == 30);
    CHECK(t.sample({UINT64_MAX - 1}).status == Status::invalid);
    CHECK(t.sample({UINT64_MAX}).status == Status::invalid);
    MonotonicTimeline overflow({0}, {UINT64_MAX - 1});
    CHECK(overflow.sample({2}).status == Status::overflow);
    CHECK(!overflow.sample({0}));
    // Actual steady clock, without any market input during the wait.
    auto c = config();
    c.supervision = {{2'000'000}, {4'000'000}};
    c.forecast.ttl = {1'000'000};
    Driver real(c);
    CHECK(real.market({1'000'000}).status == Status::ok);
    CHECK(real.submit({1'000'001}).status == Status::ok);
    const auto start = std::chrono::steady_clock::now();
    WakeupPump live({0}, {1'000'001}, {10'000'000});
    std::this_thread::sleep_until(start + std::chrono::nanoseconds(1'000'000));
    const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(
                             std::chrono::steady_clock::now() - start)
                             .count();
    CHECK(elapsed >= 0);
    o = live.poll({static_cast<std::uint64_t>(elapsed)}, *real.core,
                  [&](Time now) { CHECK(real.timer(now).consumed); });
    CHECK(o.due && real.core->last_outcome().generated_cancels == 1 &&
          real.core->account().pending_buy.value == 2);
}
void faults() {
    Driver d(config());
    CHECK(d.market({100}).status == Status::ok);
    WakeupPump w({10}, {100}, {1});
    unsigned calls{};
    bool threw{};
    try {
        (void)w.poll({11}, *d.core, [&](Time) {
            ++calls;
            throw std::runtime_error("IO");
        });
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw && calls == 1);
    CHECK(w.poll({12}, *d.core, [&](Time) { ++calls; }).status == Status::wrong_state);
    CHECK(calls == 1);
    WakeupPump not_committed({10}, {100}, {1});
    CHECK(not_committed.poll({11}, *d.core, [](Time) {}).status == Status::conflict);
    CHECK(!not_committed.next(*d.core));
    // An unrelated action already advanced time: matching now alone is no proof.
    CHECK(d.timer({101}).consumed);
    WakeupPump same_now({10}, {100}, {1});
    CHECK(same_now.poll({11}, *d.core, [](Time) {}).status == Status::conflict);
    WakeupPump regression({10}, {100}, {1});
    CHECK(regression.poll({9}, *d.core, [](Time) {}).status == Status::invalid);
    CHECK(regression.poll({11}, *d.core, [](Time) {}).status == Status::wrong_state);
    for (auto heartbeat : {UINT64_C(0), UINT64_MAX}) {
        threw = false;
        try {
            WakeupPump invalid({0}, {1}, {heartbeat});
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        CHECK(threw);
    }
    // Stale target stops working orders even with a quote that is still fresh.
    auto c = config();
    c.supervision = {{100}, {200}};
    c.forecast.ttl = {5};
    Driver late(c);
    CHECK(late.market({100}).status == Status::ok);
    CHECK(late.submit({101}).status == Status::ok);
    CHECK(late.timer({106}).generated_cancels == 1);
    CHECK(!late.core->last_outcome().permission.may_increase &&
          !late.core->last_outcome().permission.may_reduce);
    Event f{};
    f.kind = EventKind::fill;
    f.fill = {1, 1, c.identity, {1}, {100'005'000}, {1000}, {103}, {107}};
    CHECK(late.event(f, {107}).account.position.value == 1);
    CHECK(late.core->account().pending_buy.value == 1);
    CHECK(late.market({108}, 2, true).permission.state == OperationalState::recovering);
    Event ack{};
    ack.kind = EventKind::cancel_accepted;
    ack.reference = 1;
    ack.exchange = {107};
    CHECK(late.event(ack, {109}).status == Status::ok);
    CHECK(late.market({110}, 3, true).permission.may_increase);
    auto degraded = config();
    degraded.supervision = {{5}, {20}};
    degraded.forecast.ttl = {10};
    Driver expired(degraded);
    CHECK(expired.market({100}).status == Status::ok);
    CHECK(expired.timer({106}).permission.may_reduce);
    CHECK(!expired.timer({111}).permission.may_reduce);
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 2)
            return 2;
        const std::string g = argv[1];
        if (g == "clocks")
            clocks();
        else if (g == "deadlines")
            deadlines();
        else if (g == "pump")
            pump();
        else if (g == "faults")
            faults();
        else
            return 2;
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
