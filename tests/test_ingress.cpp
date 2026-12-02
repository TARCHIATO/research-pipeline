#include "../scenarios/service_fixture.hpp"
#include "research/ingress.hpp"
#include <atomic>
#include <fstream>
#include <iostream>
#include <thread>
#include <vector>
namespace {
using namespace research;
using namespace research::qualification;
unsigned checks{};
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
struct Driver {
    SourceConfig config{service_config()};
    std::unique_ptr<SessionEngine> core{std::make_unique<SessionEngine>(config.account)};
    std::unique_ptr<RecordedRuntime> runtime{std::make_unique<RecordedRuntime>(config)};
    std::unique_ptr<NativeFixture> owner{std::make_unique<NativeFixture>(
        native_bridge_config().source, service_local({1'000'000'000}))};
    Time initial{service_local({1'000'000'000})};
    SourceOutcome dispatch(SourceInput i) {
        const auto wire = encode_source_input(i);
        CHECK(wire);
        const auto decoded = decode_source_input(wire.value.view());
        CHECK(decoded);
        return runtime->apply(
            decoded.value, [&]() -> const SessionEngine& { return *core; },
            [&](const Event& e) { return core->apply(e); });
    }
    SourceInput command(ServiceKind kind, Time now) {
        return service_command(*runtime, kind, now);
    }
    void boot() {
        auto i = command(ServiceKind::boot, {initial.value - 1000});
        CHECK(dispatch(i).source_status == Status::ok);
        i = command(ServiceKind::calibration, {initial.value - 900});
        i.service.calibration = service_calibration(1);
        CHECK(dispatch(i).source_status == Status::ok);
    }
    SourceInput snapshot(Time now) {
        SourceInput i{};
        i.kind = SourceKind::snapshot;
        i.available = now;
        i.observed = owner->latest();
        CHECK(owner->snapshot(i.snapshot));
        service_envelope(i);
        return i;
    }
};
void codec() {
    auto c = service_config();
    auto encoded = encode_source_config(c);
    CHECK(encoded && encoded.value.size == 773);
    auto decoded = decode_source_config(encoded.value.view());
    CHECK(decoded && decoded.value.service.required && decoded.value.service.authority == 12);
    auto again = encode_source_config(decoded.value);
    CHECK(again && again.value.size == encoded.value.size &&
          std::equal(again.value.view().begin(), again.value.view().end(),
                     encoded.value.view().begin()));
    Driver d;
    d.boot();
    auto s = d.snapshot({d.initial.value + 205});
    auto w = encode_source_input(s);
    CHECK(w && w.value.size == 315);
    auto r = decode_source_input(w.value.view());
    CHECK(r && r.value.clock.raw_source[0].value == 1'000'000'000);
    for (std::size_t n = 0; n < w.value.size; ++n)
        CHECK(!decode_source_input(w.value.view().first(n)));
    s.clock.count = 65;
    CHECK(!encode_source_input(s));
    for (auto k :
         {ServiceKind::boot, ServiceKind::calibration, ServiceKind::fault, ServiceKind::resume}) {
        auto i = d.command(k, {d.initial.value + 300});
        i.service.calibration = service_calibration(1);
        w = encode_source_input(i);
        CHECK(w && w.value.size == 112);
        r = decode_source_input(w.value.view());
        CHECK(r && r.value.service.kind == k && r.value.service.calibration.offset_ns == 1'000'000);
    }
    ServicePolicy bad = c.service;
    bad.clocks.require_source_delay = false;
    CHECK(!valid_service_policy(bad));
}
void clocks() {
    Driver d;
    d.boot();
    CHECK(!d.core->last_outcome().permission.may_increase);
    auto s = d.snapshot({d.initial.value + 205});
    CHECK(d.dispatch(s).source_status == Status::ok);
    CHECK(d.runtime->service().phase == ServicePhase::preparing);
    auto resume = d.command(ServiceKind::resume, {d.initial.value + 206});
    CHECK(d.dispatch(resume).source_status == Status::ok);
    CHECK(d.runtime->service().phase == ServicePhase::admitted &&
          !d.core->last_outcome().permission.may_increase);
    s.available.value += 2;
    s.clock.received = s.available;
    s.clock.boot = 2;
    CHECK(d.dispatch(s).source_status == Status::incompatible);
    CHECK(d.runtime->service().phase == ServicePhase::suspended);
    // Stale pre-fault snapshots cannot reopen the service, even when dequeued later.
    s.clock.boot = 1;
    s.available.value += 1;
    s.clock.received = s.available;
    CHECK(d.dispatch(s).source_status == Status::stale);
    Driver other;
    other.boot();
    auto symbol = other.snapshot({other.initial.value + 205});
    CHECK(other.dispatch(symbol).source_status == Status::ok);
    symbol.snapshot.instrument.symbol[0] = 'X';
    symbol.available.value += 1;
    symbol.clock.received = symbol.available;
    CHECK(other.dispatch(symbol).source_status == Status::incompatible);
    ServiceState state(service_config().service);
    ServiceCommand cmd{};
    cmd.kind = ServiceKind::boot;
    cmd.id = 1;
    cmd.authority = 12;
    cmd.boot = 1;
    CHECK(state.command(cmd, {10}) == Status::ok);
    cmd.kind = ServiceKind::calibration;
    cmd.id = 2;
    cmd.calibration = service_calibration(1);
    cmd.calibration.valid_until = {100};
    CHECK(state.command(cmd, {11}) == Status::ok);
    ClockEnvelope e{1, 77, 1, {50}, 1, {}};
    const auto raw = Time{100000};
    CHECK(state.normalize(raw, e, {50}).status == Status::future);
    CHECK(state.next_wakeup({99}).value.value == 101);
    CHECK(!state.expire({100}));
    CHECK(state.expire({101}));
    CHECK(state.view().reason == Status::stale);
    cmd.kind = ServiceKind::boot;
    cmd.id = 3;
    cmd.boot = 1;
    cmd.expected_boot = 1;
    CHECK(state.command(cmd, {102}) == Status::incompatible);
    cmd.boot = 2;
    CHECK(state.command(cmd, {103}) == Status::ok);
    CHECK(state.view().calibration.revision == 0 && !state.view().snapshot);
    cmd.kind = ServiceKind::resume;
    cmd.id = 4;
    CHECK(state.command(cmd, {104}) == Status::unavailable);
}
void queue() {
    auto inbox = std::make_unique<BoundedInbox<4>>();
    SourceInput input{};
    input.kind = SourceKind::action;
    input.action.kind = EventKind::cash_posting;
    input.action.cash.id = 1;
    CHECK(inbox->offer(input) == Status::ok);
    input.action.cash.id = 2;
    CHECK(inbox->offer(input) == Status::ok);
    input.action.cash.id = 3;
    CHECK(inbox->offer(input) == Status::ok);
    input.action.cash.id = 4;
    CHECK(inbox->offer(input) == Status::ok);
    input.action.cash.id = 5;
    CHECK(inbox->offer(input) == Status::capacity);
    CHECK(inbox->size() == 4 && inbox->rejections() == 1 &&
          inbox->take_fault() == Status::capacity);
    CHECK(inbox->offer(input) == Status::capacity);
    CHECK(inbox->loss_latched() &&
          inbox->take_fault() == Status::ok); // one notice per loss episode
    SourceBytes bytes{};
    for (std::uint64_t i = 1; i <= 4; ++i) {
        CHECK(inbox->pop(bytes));
        const auto x = decode_source_input(bytes.view());
        CHECK(x && x.value.action.cash.id == i);
    }
    CHECK(!inbox->pop(bytes));
    CHECK(inbox->offer(input) == Status::ok);
    CHECK(inbox->pop(bytes));
    CHECK(decode_source_input(bytes.view()).value.action.cash.id == 5);
    // Concurrent producers, unique IDs, FIFO per producer; no silent overwrite.
    auto concurrent = std::make_unique<BoundedInbox<8>>();
    constexpr unsigned per = 50;
    std::array<std::thread, 3> producers;
    for (unsigned p = 0; p < 3; ++p)
        producers[p] = std::thread([&, p] {
            for (unsigned i = 1; i <= per; ++i) {
                SourceInput in{};
                in.kind = SourceKind::action;
                in.action.kind = EventKind::cash_posting;
                in.action.cash.id = (p + 1) * 1000 + i;
                while (concurrent->offer(in) == Status::capacity)
                    std::this_thread::yield();
            }
        });
    std::array<unsigned, 3> last{};
    unsigned consumed{};
    while (consumed < per * 3) {
        if (!concurrent->pop(bytes)) {
            std::this_thread::yield();
            continue;
        }
        const auto x = decode_source_input(bytes.view());
        CHECK(x);
        const auto id = x.value.action.cash.id;
        const auto p = static_cast<std::size_t>(id / 1000 - 1);
        CHECK(p < 3);
        CHECK(id % 1000 == last[p] + 1);
        ++last[p];
        ++consumed;
    }
    for (auto& t : producers)
        t.join();
    CHECK(last[0] == per && last[1] == per && last[2] == per);
    concurrent->stop();
    CHECK(concurrent->offer(input) == Status::wrong_state);
}
void flow() {
    Driver d;
    d.boot();
    CHECK(d.dispatch(d.snapshot({d.initial.value + 205})).source_status == Status::ok);
    Time last{};
    std::int64_t ask{};
    for (std::size_t i = 0; i < macro_scale_bridge::kWarmupTicks; ++i) {
        const auto local = service_local({1'000'000'000 + i * 1'000'000});
        last = {local.value + 205};
        SourceInput in{};
        in.kind = SourceKind::batch;
        in.available = last;
        in.publish = true;
        const auto offset = static_cast<std::int64_t>((i / 100) % 5);
        if (i == 0) {
            in.count = 1;
            in.events[0] = d.owner->consume();
        } else {
            in.count = 2;
            in.events[0] = d.owner->replace(true, 9999 + offset, 1000, local);
            in.events[1] = d.owner->replace(false, 10001 + offset, 100, {local.value + 1});
        }
        service_envelope(in);
        CHECK(d.dispatch(in).source_status == Status::ok);
        if (i + 1 < macro_scale_bridge::kWarmupTicks)
            CHECK(!d.core->last_outcome().permission.may_increase);
        ask = (10001 + offset) * 10'000;
    }
    CHECK(d.runtime->service().phase == ServicePhase::preparing);
    CHECK(!d.core->last_outcome().permission.may_increase &&
          d.core->last_outcome().native_remaining.value == 0);
    CHECK(d.dispatch(d.command(ServiceKind::resume, {last.value + 1})).source_status == Status::ok);
    CHECK(!d.core->last_outcome().permission.may_increase);
    SourceInput refresh{};
    refresh.kind = SourceKind::timer;
    refresh.available = {last.value + 2};
    (void)d.dispatch(refresh);
    last.value += 3;
    CHECK(d.core->last_outcome().suggested_delta.value > 0);
    SourceInput order{};
    order.kind = SourceKind::action;
    order.available = {last.value + 1};
    order.action.kind = EventKind::submit;
    order.action.order = {1,
                          d.core->last_outcome().decision.id,
                          d.config.account.identity,
                          Side::buy,
                          {1},
                          order.available};
    service_envelope(order);
    CHECK(d.dispatch(order).source_status == Status::ok);
    CHECK(d.core->account().pending_buy.value == 1);
    auto f = d.command(ServiceKind::fault, {last.value + 2});
    f.service.reason = Status::capacity;
    CHECK(d.dispatch(f).source_status == Status::ok);
    CHECK(d.core->cancel(1) != nullptr && d.core->account().pending_buy.value == 1);
    SourceInput fill{};
    fill.kind = SourceKind::action;
    fill.available = {last.value + 3};
    fill.action.kind = EventKind::fill;
    fill.action.fill = {1,     1,      d.config.account.identity, {1},
                        {ask}, {1000}, {last.value + 1},          fill.available};
    service_envelope(fill);
    fill.clock.boot = 0; // bad metadata must not discard reality
    CHECK(d.dispatch(fill).source_status == Status::ok);
    fill.available.value += 1;
    CHECK(d.dispatch(fill).source_status == Status::duplicate);
    CHECK(d.core->account().position.value == 1 && d.core->account().pending_buy.value == 0);
    order.available = {last.value + 4};
    order.action.order.id = 2;
    service_envelope(order);
    CHECK(d.dispatch(order).source_status != Status::ok);
    CHECK(d.core->order(2) == nullptr);
    SourceInput ack{};
    ack.kind = SourceKind::action;
    ack.available = {last.value + 5};
    ack.action.kind = EventKind::cancel_accepted;
    ack.action.reference = 1;
    ack.action.exchange = {last.value + 2};
    CHECK(d.dispatch(ack).source_status == Status::ok);
    const Time fresh{last.value + 1000};
    (void)d.owner->replace(true, 9999, 1000, fresh);
    (void)d.owner->replace(false, 10001, 100, {fresh.value + 1});
    auto repaired = d.snapshot({fresh.value + 206});
    CHECK(d.dispatch(repaired).source_status == Status::ok);
    CHECK(d.dispatch(d.command(ServiceKind::resume, {fresh.value + 207})).source_status ==
          Status::ok);
    refresh.available = {fresh.value + 208};
    (void)d.dispatch(refresh);
    CHECK(!d.core->last_outcome().permission.may_increase &&
          d.core->last_outcome().native_remaining.value == 0);
    // Calibration expiry has its own exact deadline, even before quote/native TTL.
    Driver short_clock;
    auto b = short_clock.command(ServiceKind::boot, {short_clock.initial.value - 1000});
    CHECK(short_clock.dispatch(b).source_status == Status::ok);
    auto c = short_clock.command(ServiceKind::calibration, {short_clock.initial.value - 900});
    c.service.calibration = service_calibration(1);
    c.service.calibration.valid_until = {short_clock.initial.value + 500};
    CHECK(short_clock.dispatch(c).source_status == Status::ok);
    CHECK(short_clock.dispatch(short_clock.snapshot({short_clock.initial.value + 205}))
              .source_status == Status::ok);
    CHECK(short_clock
              .dispatch(short_clock.command(ServiceKind::resume, {short_clock.initial.value + 206}))
              .source_status == Status::ok);
    CHECK(short_clock.runtime->next_wakeup(short_clock.core->now()).value.value ==
          short_clock.initial.value + 501);
    SourceInput timer{};
    timer.kind = SourceKind::timer;
    timer.available = {short_clock.initial.value + 501};
    (void)short_clock.dispatch(timer);
    CHECK(short_clock.runtime->service().phase == ServicePhase::suspended);
}
void durable(const std::filesystem::path& root) {
    std::filesystem::create_directories(root);
    auto c = service_config();
    auto service = IngressService<2>::start(
        DurableRecordedRuntime::create(root / "source", root / "account", c), 1, {100});
    auto cal = service_calibration(1);
    CHECK(service->configure(cal, {0}).source_status == Status::ok);
    SourceInput action{};
    action.kind = SourceKind::action;
    action.action.kind = EventKind::timer;
    CHECK(service->offer(action) == Status::ok);
    CHECK(service->offer(action) == Status::ok);
    CHECK(service->offer(action) == Status::capacity);
    auto step = service->poll({1});
    CHECK(step.queue_fault && step.dequeued && step.depth == 1);
    CHECK(service->runtime().service().phase == ServicePhase::suspended);
    (void)service->poll({2});
    CHECK(service->depth() == 0);
    // A clock read after a blocking operation must be used for queued input.
    CHECK(service->offer(action) == Status::ok);
    std::uint64_t clock_reads{};
    const auto refreshed =
        service->poll_with_clock([&] { return Time{3 + (clock_reads++) * 1'000'000}; });
    CHECK(refreshed.dequeued && refreshed.durable_input_sequence > 0);
    CHECK(service->runtime().engine().now().value >= 2'000'103);

    service.reset();
    auto reopened = DurableRecordedRuntime::open(root / "source", root / "account");
    const auto before = reopened->input_sequence();
    bool rejected{};
    try {
        (void)reopened->append({});
    } catch (const JournalError&) {
        rejected = true;
    }
    CHECK(rejected && reopened->input_sequence() == before);
    service = IngressService<2>::start(std::move(reopened), 2, {10'000'000});
    CHECK(service->runtime().service().boot == 2 &&
          service->runtime().service().calibration.revision == 0 &&
          !service->runtime().engine().last_outcome().permission.may_increase);
    // Wait is interruptible by stop; shutdown commits suspension before returning.
    std::exception_ptr failure;
    std::atomic<bool> entered{};
    std::thread worker([&] {
        try {
            entered = true;
            service->run();
        } catch (...) {
            failure = std::current_exception();
        }
    });
    while (!entered.load())
        std::this_thread::yield();
    service->request_stop();
    worker.join();
    if (failure)
        std::rethrow_exception(failure);
    CHECK(service->runtime().service().phase == ServicePhase::suspended);
    CHECK(service->offer(action) == Status::wrong_state);
    auto broken = IngressService<2>::start(
        DurableRecordedRuntime::create(root / "broken.source", root / "broken.account", c), 1,
        {100});
    std::array<Time, 3> readings{{{1}, {2}, {1}}};
    std::size_t cursor{};
    bool clock_rejected{};
    try {
        (void)broken->poll_with_clock([&] { return readings[std::min(cursor++, std::size_t{2})]; });
    } catch (const JournalError&) {
        clock_rejected = true;
    }
    CHECK(clock_rejected && broken->runtime().service().reason == Status::invalid);
    clock_rejected = false;
    try {
        (void)broken->poll({3});
    } catch (const JournalError&) {
        clock_rejected = true;
    }
    CHECK(clock_rejected);
    CHECK(broken->offer(action) == Status::wrong_state);
    auto admin = IngressService<2>::start(
        DurableRecordedRuntime::create(root / "admin.source", root / "admin.account", c), 1, {100});
    CHECK(admin->configure(cal, {2}).source_status == Status::ok);
    clock_rejected = false;
    try {
        (void)admin->configure(cal, {1});
    } catch (const JournalError&) {
        clock_rejected = true;
    }
    CHECK(clock_rejected && admin->runtime().service().reason == Status::invalid);
    CHECK(admin->offer(action) == Status::wrong_state);
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc < 2)
            return 2;
        const std::string group = argv[1];
        if (group == "codec")
            codec();
        else if (group == "clocks")
            clocks();
        else if (group == "queue")
            queue();
        else if (group == "flow")
            flow();
        else if (group == "durable" && argc == 3) {
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            durable(std::filesystem::path(argv[2]) / std::to_string(stamp));
        } else
            return 2;
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
