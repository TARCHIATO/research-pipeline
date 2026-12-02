#include "../scenarios/native_fixture.hpp"
#include "research/source_report.hpp"
#include "research/wakeup.hpp"
#include <chrono>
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
using Clock = std::chrono::steady_clock;
std::uint64_t elapsed(Clock::time_point start) {
    const auto n =
        std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
    require(n >= 0, "Monotonic clock reset");
    return static_cast<std::uint64_t>(n);
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 3)
            return 2;
        const std::string mode = argv[1];
        if (mode != "directional" && mode != "parent")
            return 2;
        const bool parent = mode == "parent";
        const std::filesystem::path directory = argv[2];
        require(std::filesystem::create_directory(directory), "Output directory must be new");
        SourceConfig c{native_core_config(), native_composer_config()};
        if (parent) {
            c.account.tracking.mode = Mode::parent_execution;
            c.account.parent.source = 8;
            c.native.hjb.eta_0 = .002;
        }
        auto owner = std::make_unique<NativeFixture>();
        auto runtime = DurableRecordedRuntime::create(directory / "native.source",
                                                      directory / "full.account", c);
        SourceInput s{};
        s.kind = SourceKind::snapshot;
        s.available = {1'000'000'005};
        s.observed = owner->latest();
        require(owner->snapshot(s.snapshot), "Initial snapshot");
        require(runtime->append(s).source_status == Status::ok, "Initial snapshot apply");
        const auto action = [&](Event e, Time now) {
            SourceInput i{};
            i.kind = SourceKind::action;
            i.available = now;
            i.action = e;
            (void)runtime->append(i);
            require(runtime->engine().last_outcome().status == Status::ok, "Action rejected");
        };
        constexpr std::size_t start = macro_scale_bridge::kWarmupTicks - 1,
                              count = macro_scale_bridge::kWarmupTicks;
        std::uint64_t last{};
        std::int64_t ask{};
        for (std::size_t i = 0; i < count; ++i) {
            const auto now =
                UINT64_C(1'000'000'000) +
                (i < start ? i * 1'000'000 : start * 1'000'000 + (i - start) * 1'000'000'000);
            if (parent && i == start) {
                Event e{};
                e.kind = EventKind::parent_start;
                e.parent = {42,   8, c.account.identity, Side::buy, {3}, {now + 200'000'000'000},
                            false};
                action(e, {now + 4});
            }
            s = {};
            s.kind = SourceKind::batch;
            s.available = {now + 5};
            s.publish = true;
            const auto offset = static_cast<std::int64_t>((i / 100) % 5);
            if (i == 0) {
                s.count = 1;
                s.events[0] = owner->consume();
            } else {
                s.count = 2;
                s.events[0] = owner->replace(true, 9999 + offset, 1000, {now});
                s.events[1] = owner->replace(false, 10001 + offset, 100, {now + 1});
            }
            require(runtime->append(s).source_status == Status::ok, "Warmup source batch");
            last = now;
            ask = (10001 + offset) * 10'000;
        }
        require(runtime->engine().last_outcome().suggested_delta.value > 0,
                "Native READY child available");
        Event e{};
        e.kind = EventKind::submit;
        e.order = {1,
                   runtime->engine().last_outcome().decision.id,
                   c.account.identity,
                   Side::buy,
                   {1},
                   {last + 6},
                   parent ? 42U : 0U};
        action(e, {last + 6});
        e = {};
        e.kind = EventKind::transmitted;
        e.reference = 1;
        action(e, {last + 7});
        e.kind = EventKind::accepted;
        e.exchange = {last + 7};
        action(e, {last + 8});
        const auto origin = runtime->engine().now();
        const auto deadline = runtime->engine().next_wakeup();
        require(static_cast<bool>(deadline), "Expected native validity deadline");
        const auto anchor = Clock::now();
        WakeupPump pump({0}, origin, {5'000'000});
        std::ofstream wakes(directory / "wakes.csv");
        wakes << "scheduled_ns,actual_ns,lateness_ns,completed_ns,account_events,cancel_id\n";
        unsigned timers{};
        std::uint64_t effect{};
        while (runtime->engine().cancel(1) == nullptr) {
            require(elapsed(anchor) < 1'000'000'000, "Host failed to wake within scenario guard");
            const auto next = pump.next(runtime->engine());
            require(static_cast<bool>(next), "Pump next deadline");
            std::this_thread::sleep_until(
                anchor + std::chrono::nanoseconds(next.value.value - origin.value));
            const auto w = pump.poll({elapsed(anchor)}, runtime->engine(), [&](Time now) {
                SourceInput i{};
                i.kind = SourceKind::timer;
                i.available = now;
                (void)runtime->append(i);
            });
            require(w.status == Status::ok, "Monotonic poll failed");
            if (w.due) {
                ++timers;
                effect = origin.value + elapsed(anchor);
                wakes << w.scheduled.value << ',' << w.now.value << ',' << w.lateness.value << ','
                      << effect << ',' << runtime->engine().sequence() << ','
                      << (runtime->engine().cancel(1) ? 1 : 0) << '\n';
            }
        }
        const auto cancel_time = runtime->engine().cancel(1)->requested;
        require(cancel_time.value >= deadline.value.value, "No premature cancellation");
        require(runtime->engine().account().pending_buy.value == 1,
                "Cancellation keeps reservation");
        require(!runtime->engine().last_outcome().permission.may_increase,
                "Expired native forbids increase");
        SourceInput blocked{};
        blocked.kind = SourceKind::action;
        blocked.available = {cancel_time.value + 1};
        blocked.action.kind = EventKind::submit;
        blocked.action.order = {2,
                                runtime->engine().last_outcome().decision.id,
                                c.account.identity,
                                Side::buy,
                                {1},
                                blocked.available,
                                parent ? 42U : 0U};
        (void)runtime->append(blocked);
        const auto blocked_status = runtime->engine().last_outcome().status;
        require(blocked_status != Status::ok && runtime->engine().order(2) == nullptr,
                "New child blocked while dependency expired");
        e = {};
        e.kind = EventKind::fill;
        e.fill = {1,     1,      c.account.identity, {1},
                  {ask}, {1000}, {last + 9},         {cancel_time.value + 2}};
        action(e, {cancel_time.value + 2});
        e = {};
        e.kind = EventKind::cancel_accepted;
        e.reference = 1;
        e.exchange = cancel_time;
        action(e, {cancel_time.value + 3});
        require(runtime->engine().account().position.value == 1 &&
                    runtime->engine().account().pending_buy.value == 0,
                "Late fill accounted");
        // A delta cannot recover a book invalidated by native expiry.
        const Time recovery{cancel_time.value + 1000};
        s = {};
        s.kind = SourceKind::batch;
        s.available = {recovery.value + 5};
        s.publish = true;
        s.count = 2;
        s.events[0] = owner->replace(true, 9999, 1000, recovery);
        s.events[1] = owner->replace(false, 10001, 100, {recovery.value + 1});
        require(runtime->append(s).source_status != Status::ok,
                "Delta must not recover expired book");
        require(!runtime->engine().last_outcome().permission.may_increase, "Delta kept suspension");
        s = {};
        s.kind = SourceKind::snapshot;
        s.available = {recovery.value + 6};
        s.observed = {recovery.value + 1};
        require(owner->snapshot(s.snapshot), "Recovery snapshot");
        require(runtime->append(s).source_status == Status::ok, "Recovery bootstrap");
        require(!runtime->engine().last_outcome().permission.may_increase,
                "Snapshot alone is not analytic READY");
        {
            std::ofstream report(directory / "full.json");
            source_report(report, runtime->input_sequence(), runtime->engine());
        }
        std::ofstream metrics(directory / "metrics.json");
        metrics
            << "{\n  \"source_hash\":\"" << source_hash << "\",\n  \"mode\":\"" << mode
            << "\",\n  \"scope\":\"actual steady-clock wakeups after deterministic native warmup; "
               "durable local cancellation request, no venue routing\",\n  \"warmup_frames\":"
            << count << ",\n  \"origin_ns\":" << origin.value
            << ",\n  \"first_dependency_deadline_ns\":" << deadline.value.value
            << ",\n  \"cancel_requested_ns\":" << cancel_time.value
            << ",\n  \"detection_lateness_ns\":" << cancel_time.value - deadline.value.value
            << ",\n  \"cancel_commit_completed_ns\":" << effect
            << ",\n  \"effect_lateness_ns\":" << effect - deadline.value.value
            << ",\n  \"timers\":" << timers
            << ",\n  \"blocked_submit_status\":" << static_cast<unsigned>(blocked_status)
            << ",\n  \"position_after_late_fill\":1,\n  \"delta_recovery_blocked\":true,\n  "
               "\"snapshot_requires_warmup\":true\n}\n";
        std::cout << "Native " << mode << ": " << timers
                  << " monotonic wakes, cancellation and late fill verified\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
