#include "../scenarios/service_fixture.hpp"
#include "research/ingress.hpp"
#include "research/source_report.hpp"
#include <atomic>
#include <fstream>
#include <iostream>
#include <thread>
namespace {
using namespace research;
using namespace research::qualification;
void require(bool v, const char* s) {
    if (!v)
        throw std::runtime_error(s);
}
void save(const std::filesystem::path& p, const DurableRecordedRuntime& r) {
    std::ofstream out(p);
    service_report(out, r.input_sequence(), r.engine(), r.service());
}
void prepare(const std::filesystem::path& dir, bool parent) {
    require(std::filesystem::create_directory(dir), "New ingress output directory required");
    auto c = service_config(parent);
    auto owner = std::make_unique<NativeFixture>(native_bridge_config().source,
                                                 service_local({1'000'000'000}));
    auto r = DurableRecordedRuntime::create(dir / "full.source", dir / "full.account", c);
    const auto initial = owner->latest();
    auto i = service_command(*r, ServiceKind::boot, {initial.value - 1000});
    require(r->append(i).source_status == Status::ok, "Service boot1");
    i = service_command(*r, ServiceKind::calibration, {initial.value - 900});
    i.service.calibration = service_calibration(1);
    require(r->append(i).source_status == Status::ok, "Service calibration1");
    i = {};
    i.kind = SourceKind::snapshot;
    i.available = {initial.value + 205};
    i.observed = initial;
    require(owner->snapshot(i.snapshot), "Native snapshot");
    service_envelope(i);
    require(r->append(i).source_status == Status::ok, "Clocked snapshot");
    i = service_command(*r, ServiceKind::resume, {initial.value + 205});
    require(r->append(i).source_status == Status::ok, "Service admission1");
    Time last{};
    std::int64_t ask{};
    for (std::size_t n = 0; n < macro_scale_bridge::kWarmupTicks; ++n) {
        const auto t = service_local({1'000'000'000 + n * 1'000'000});
        last = {t.value + 205};
        if (parent && n + 1 == macro_scale_bridge::kWarmupTicks) {
            SourceInput mandate{};
            mandate.kind = SourceKind::action;
            mandate.available = {last.value - 1};
            mandate.action.kind = EventKind::parent_start;
            mandate.action.parent = {
                42, 8, c.account.identity, Side::buy, {9}, {last.value + 500'000'000}, false};
            service_envelope(mandate);
            require(r->append(mandate).source_status == Status::ok, "Parent mandate");
        }
        i = {};
        i.kind = SourceKind::batch;
        i.available = last;
        i.publish = true;
        const auto offset = static_cast<std::int64_t>((n / 100) % 5);
        if (n == 0) {
            i.count = 1;
            i.events[0] = owner->consume();
        } else {
            i.count = 2;
            i.events[0] = owner->replace(true, 9999 + offset, 1000, t);
            i.events[1] = owner->replace(false, 10001 + offset, 100, {t.value + 1});
        }
        service_envelope(i);
        require(r->append(i).source_status == Status::ok, "Clocked native batch");
        ask = (10001 + offset) * 10'000;
    }
    require(r->engine().last_outcome().suggested_delta.value == 4, "Native child quantum budget4");
    const auto action = [&](Event e, Time now) {
        SourceInput in{};
        in.kind = SourceKind::action;
        in.available = now;
        in.action = e;
        service_envelope(in);
        require(r->append(in).source_status == Status::ok, "Prepare action");
    };
    Event e{};
    e.kind = EventKind::submit;
    e.order = {1,
               r->engine().last_outcome().decision.id,
               c.account.identity,
               Side::buy,
               {3},
               {last.value + 1},
               parent ? 42U : 0U};
    action(e, {last.value + 1});
    e = {};
    e.kind = EventKind::transmitted;
    e.reference = 1;
    action(e, {last.value + 2});
    e.kind = EventKind::accepted;
    e.exchange = {last.value + 2};
    action(e, {last.value + 3});
    e = {};
    e.kind = EventKind::fill;
    e.fill = {1, 1, c.account.identity, {1}, {ask}, {1000}, {last.value + 3}, {last.value + 4}};
    action(e, {last.value + 4});
    require(r->engine().account().pending_buy.value == 2 &&
                r->engine().last_outcome().native_remaining.value == 1,
            "Live reservation and unused quota before restart");
    save(dir / "prepared.json", *r);
    std::ofstream boundary(dir / "restart_boundary.txt");
    boundary << r->engine().sequence() + 1 << '\n';
}
void resume(const std::filesystem::path& dir) {
    // Load a previously accepted snapshot for an intentional old-boot replay.
    SourceInput old{};
    {
        auto source = SourceJournal::open(dir / "full.source");
        std::uint64_t cursor{};
        while (true) {
            auto in = source->read(cursor);
            require(static_cast<bool>(in), "Find recorded snapshot");
            if (in.value.kind == SourceKind::clocked_snapshot) {
                old = in.value;
                break;
            }
        }
    }
    auto r = DurableRecordedRuntime::open(dir / "full.source", dir / "full.account");
    const auto account = r->engine().account();
    const auto prepared_time = r->engine().now();
    const auto parent = r->engine().parent();
    const auto old_until = r->engine().last_outcome().native.valid_until;
    const auto ask = r->engine().order(1)->request.side == Side::buy ? Price{100'020'000} : Price{};
    bool bypass_rejected{};
    try {
        SourceInput timer{};
        timer.available = prepared_time;
        (void)r->append(timer);
    } catch (const JournalError& e) {
        bypass_rejected = e.failure() == JournalFailure::incompatible;
    }
    require(bypass_rejected, "Reopened service must require new boot");
    const Time origin{prepared_time.value + 1'000'000};
    require(origin.value < old_until.value, "Restart before old quota TTL");
    auto service = IngressService<2>::start(std::move(r), 2, origin);
    const auto& after = service->runtime().engine().account();
    require(after.cash == account.cash && after.position == account.position &&
                after.fees == account.fees && after.financing == account.financing &&
                after.pending_buy == account.pending_buy &&
                after.pending_buy_cash == account.pending_buy_cash &&
                after.pending_buy_fees == account.pending_buy_fees &&
                after.pending_sell == account.pending_sell &&
                after.pending_sell_cash == account.pending_sell_cash &&
                after.fill_count == account.fill_count,
            "Boot conserves financial state");
    require(service->runtime().engine().cancel(1) != nullptr &&
                service->runtime().engine().last_outcome().native_remaining.value == 0,
            "Boot withdraws quota and cancels child");
    require(service->runtime().engine().parent().mandate == parent.mandate,
            "Parent mandate unchanged across boot");
    auto fill = [&](std::uint64_t id) {
        SourceInput in{};
        in.kind = SourceKind::action;
        in.action.kind = EventKind::fill;
        in.action.fill = {
            id, 1, {1, 1, 1}, {1}, ask, {1000}, {prepared_time.value - 1}, {origin.value}};
        return in;
    };
    auto second = fill(2), third = fill(3);
    require(service->offer(second) == Status::ok, "Queue accepts fact2");
    old.sequence = 0;
    require(service->offer(old) == Status::ok, "Queue keeps old snapshot to reject");
    require(service->offer(third) == Status::capacity,
            "Backpressure retains fact3 caller ownership");
    const auto first = service->poll({0});
    require(first.queue_fault && first.dequeued, "Overflow handled before dequeue");
    require(service->runtime().engine().account().position.value == 2, "Late fact2 booked");
    require(service->offer(third) == Status::ok, "Retry accepted after room available");
    const auto stale = service->poll({1});
    require(stale.outcome.source_status == Status::incompatible, "Old boot snapshot refused");
    (void)service->poll({2});
    require(service->runtime().engine().account().position.value == 3 &&
                service->runtime().engine().account().pending_buy.value == 0,
            "Retried fact3 booked exactly once");
    // The consumer waits on the condition variable; a producer wakes it with an ack.
    SourceInput ack{};
    ack.kind = SourceKind::action;
    ack.action.kind = EventKind::cancel_accepted;
    ack.action.reference = 1;
    ack.action.exchange = origin;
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
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    require(service->offer(ack) == Status::ok, "Ack wakes service wait");
    service->request_stop();
    worker.join();
    if (failure)
        std::rethrow_exception(failure);
    require(service->runtime().engine().account().cash.value == 99'699'937'000 &&
                service->runtime().engine().account().fees.value == 3000,
            "Final financial conservation");
    require(service->runtime().engine().last_outcome().unresolved_cancels == 0,
            "Shutdown drains accepted acknowledgement");
    require(service->rejections() == 1 && service->depth() == 0, "Bounded queue fully drained");
    save(dir / "full.json", service->runtime());
    std::ofstream metrics(dir / "metrics.json");
    metrics << "{\n  \"source_hash\":\"" << source_hash
            << "\",\n  \"capacity\":2,\n  \"rejected_offers\":1,\n  "
               "\"retried_financial_facts\":1,\n  \"boot\":2,\n  \"restart_origin_ns\":"
            << origin.value << ",\n  \"prepared_time_ns\":" << prepared_time.value
            << ",\n  \"old_quota_until_ns\":" << old_until.value
            << ",\n  \"reopen_bypass_rejected\":true,\n  \"old_snapshot_blocked\":true,\n  "
               "\"shutdown_drained\":true,\n  \"pending_buy_before_restart\":2,\n  "
               "\"unused_quota_before_restart\":1\n}\n";
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc < 3)
            return 2;
        const std::string mode = argv[1];
        if (mode == "prepare" && argc == 4)
            prepare(argv[2], std::string(argv[3]) == "parent");
        else if (mode == "resume" && argc == 3)
            resume(argv[2]);
        else
            return 2;
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
