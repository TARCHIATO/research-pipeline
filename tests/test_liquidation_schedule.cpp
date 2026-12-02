#include "../scenarios/schedule_fixture.hpp"
#include <iostream>
#include <sys/wait.h>
#include <unistd.h>
using namespace research;
using namespace research::qualification;
namespace ls = research::liquidation_schedule;
namespace {
unsigned checks{};
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
void calendar() {
    auto fixture_owner = std::make_unique<ScheduleFixture>();
    auto& f = *fixture_owner;
    auto w = std::make_unique<ls::Workspace>();
    std::array<ls::Step, 16> steps{};
    auto p = ls::project(f.input, f.ledger, {}, *w, steps);
    CHECK(p.status == Status::ok && p.completed == 4 && p.trace_rows == 8);
    CHECK(p.scenarios[0].first_submit.value == 110); // terminal99 + H10 +1
    CHECK(p.scenarios[0].last_submit.value == 123 && p.scenarios[0].completion.value == 125);
    CHECK(steps[0].quota_before.value == 0 && steps[0].quota_after.value == 1 &&
          steps[0].quota_release.value == 123);
    CHECK(steps[1].waits & ls::quota_wait);
    CHECK(p.scenarios[0].reserved.value == 2 && p.scenarios[0].remaining.value == 0);
    CHECK(f.ledger.account().position.value == 2); // model is not the account
}
void boundary() {
    auto fixture_owner = std::make_unique<ScheduleFixture>(1, 1);
    auto& f = *fixture_owner;
    auto w = std::make_unique<ls::Workspace>();
    std::array<ls::Step, 4> trace{};
    for (std::uint64_t now : {108ULL, 109ULL, 110ULL}) {
        f.input.now = {now};
        f.input.native_not_before = {now};
        auto p = ls::project(f.input, f.ledger, {}, *w, trace);
        CHECK(p.status == Status::ok);
        CHECK(p.scenarios[0].first_submit.value == 110); // inclusive terminal+H
    }
    f.input.now = {111};
    f.input.native_not_before = {111};
    CHECK(ls::project(f.input, f.ledger, {}, *w).scenarios[0].first_submit.value == 111);
}
void pacing() {
    auto fixture_owner = std::make_unique<ScheduleFixture>(2, 100);
    auto& f = *fixture_owner;
    auto w = std::make_unique<ls::Workspace>();
    std::array<ls::Step, 16> trace{};
    f.input.risk.budget.liquidation_horizon = {1000};
    f.input.inputs.liquidation_horizon = {1000};
    f.input.pacer = risk_liquidation::Pacer({true, {1}}, {1000});
    CHECK(f.input.pacer.publish({100}, {1000000}, {100}) == Status::ok);
    auto p = ls::project(f.input, f.ledger, {}, *w, trace);
    CHECK(p.status == Status::ok);
    CHECK(trace[0].submitted.value == 100 && trace[1].submitted.value == 110 &&
          trace[1].waits & ls::pacing_wait);
    CHECK(trace[1].filled.value == 112 && trace[1].credit_lo == 0);
}
void latency() {
    auto fixture_owner = std::make_unique<ScheduleFixture>(2, 100, 10, false);
    auto& f = *fixture_owner;
    auto w = std::make_unique<ls::Workspace>();
    std::array<ls::Step, 16> trace{};
    f.input.risk.policy.tracking.max_child = {1};
    ls::Assumptions a{};
    a.additional_fill_latency = {3};
    a.minimum_interval = {7};
    auto p = ls::project(f.input, f.ledger, a, *w, trace);
    CHECK(p.status == Status::ok);
    CHECK(trace[0].submitted.value == 100 && trace[0].filled.value == 105);
    CHECK(trace[1].submitted.value == 107 && trace[1].filled.value == 112 &&
          trace[1].waits & ls::cadence_wait);
    CHECK(p.scenarios[0].fill_time.value == 10 && p.scenarios[0].idle.value == 2);
}
void commitments() {
    RiskDriver d(schedule_config());
    seed_schedule(d, true);
    auto w = std::make_unique<ls::Workspace>();
    std::array<ls::Step, 16> trace{};
    const auto digest = d.core().digest();
    auto p = d.core().project_liquidation({}, *w, trace);
    CHECK(p.status == Status::unavailable && p.reason == ls::Reason::unresolved_live);
    ls::Assumptions a{};
    a.resolve_live = true;
    a.resolution_latency = {3};
    p = d.core().project_liquidation(a, *w, trace);
    CHECK(p.status == Status::ok && p.scenarios[0].inventory.value == 0 &&
          p.scenarios[1].inventory.value == 1);
    CHECK(p.scenarios[0].completion.value == d.time + 3 &&
          p.scenarios[1].first_submit.value >= d.time + 3);
    CHECK(p.scenarios[0].final_cash.value > p.scenarios[1].final_cash.value);
    CHECK(d.core().digest() == digest && d.core().account().pending_buy.value == 1);
}
void expiry() {
    auto fixture_owner = std::make_unique<ScheduleFixture>();
    auto& f = *fixture_owner;
    auto w = std::make_unique<ls::Workspace>();
    f.input.valid_until = {109};
    auto p = ls::project(f.input, f.ledger, {}, *w);
    CHECK(p.status == Status::stale);
    ls::Assumptions a{};
    a.extend_constant_model = true;
    p = ls::project(f.input, f.ledger, a, *w);
    CHECK(p.status == Status::ok && p.scenarios[0].model_renewal_required &&
          p.scenarios[0].readmission_required);
}
void overflow() {
    auto fixture_owner = std::make_unique<ScheduleFixture>(1, 1, UINT64_MAX, false);
    auto& f = *fixture_owner;
    auto w = std::make_unique<ls::Workspace>();
    f.input.inputs.valid_until = {UINT64_MAX};
    f.input.valid_until = {UINT64_MAX};
    auto p = ls::project(f.input, f.ledger, {}, *w);
    CHECK(p.status == Status::overflow && p.reason == ls::Reason::quota);
    auto flat_owner = std::make_unique<ScheduleFixture>(0, 0);
    auto& flat = *flat_owner;
    ls::Assumptions a{};
    a.additional_fill_latency = {UINT64_MAX};
    p = ls::project(flat.input, flat.ledger, a, *w);
    CHECK(p.status == Status::ok && p.scenarios[0].completion.value == 100);
}
void bounded() {
    auto fixture_owner = std::make_unique<ScheduleFixture>();
    auto& f = *fixture_owner;
    auto w = std::make_unique<ls::Workspace>();
    ls::Assumptions a{};
    a.max_children = 1;
    auto p = ls::project(f.input, f.ledger, a, *w);
    CHECK(p.status == Status::capacity && p.scenarios[0].remaining.value == 1);
    a.max_children = 0;
    CHECK(ls::project(f.input, f.ledger, a, *w).status == Status::invalid);
    f.input.charges = {f.charges.data(), 2};
    f.charges[1] = f.charges[0];
    CHECK(ls::project(f.input, f.ledger, {}, *w).status == Status::invalid);
    f.input.charges = {f.charges.data(), 1};
    std::array<ls::Step, 1> tiny{};
    p = ls::project(f.input, f.ledger, {}, *w, tiny);
    CHECK(p.status == Status::ok && p.trace_truncated && p.trace_rows == 8);
}
void financial() {
    auto fixture_owner = std::make_unique<ScheduleFixture>(2, 100, 10, false);
    auto& f = *fixture_owner;
    auto w = std::make_unique<ls::Workspace>();
    auto p = ls::project(f.input, f.ledger, {}, *w);
    CHECK(p.status == Status::ok);
    CHECK(p.scenarios[0].final_cash.value == 1999999560 && p.scenarios[0].final_fees.value == 400);
    f.input.risk.policy.costs.fee_per_asset = {2000000000};
    f.input.inputs.liquidation_cost = {2000000010};
    p = ls::project(f.input, f.ledger, {}, *w);
    CHECK(p.status != Status::ok); // no fictional affordable exit
}
void runtime() {
    RiskDriver d(schedule_config());
    seed_schedule(d);
    auto w = std::make_unique<ls::Workspace>();
    std::array<ls::Step, 16> trace{};
    const auto seq = d.core().sequence(), digest = d.core().digest();
    auto p = d.core().project_liquidation({}, *w, trace);
    CHECK(p.status == Status::ok && p.scenarios[0].children == 2);
    CHECK(d.core().sequence() == seq && d.core().digest() == digest &&
          d.core().account().position.value == 2);
    for (unsigned n = 0; n < 2; ++n) {
        const auto step = trace[n];
        d.time = step.submitted.value - 1;
        d.submit(3 + n, -step.quantity.value);
        schedule_fill(d, 3 + n, 3 + n, step.quantity, Side::sell, step.filled);
        CHECK(d.core().account().position == step.after && d.core().account().cash == step.cash &&
              d.core().account().fees == step.fees);
        auto next = d.core().project_liquidation({}, *w);
        CHECK(next.status == Status::ok &&
              next.scenarios[0].completion == p.scenarios[0].completion);
    }
    CHECK(d.core().account().position.value == 0);
}
void late() {
    RiskDriver d(schedule_config());
    d.market(Status::unavailable);
    d.update({10});
    d.submit(1, 1);
    Event e{};
    e.kind = EventKind::order_closure;
    e.closure = {1, 9, 1, d.config.identity, {0}, {d.time}, {d.time + 1}};
    d.emit(e);
    auto w = std::make_unique<ls::Workspace>();
    CHECK(d.core().project_liquidation({}, *w).scenarios[0].completion.value == d.time);
    e = {};
    e.kind = EventKind::fill;
    e.fill = {1, 1, d.config.identity, {1}, d.quote.ask, {100}, {d.time - 1}, {d.time + 1}};
    d.emit(e);
    auto p = d.core().project_liquidation({}, *w);
    CHECK(p.status == Status::ok);
    CHECK(p.scenarios[0].first_submit.value ==
          d.time + d.config.risk_control.budget.liquidation_horizon.value + 1);
}
void corners() {
    auto fixture_owner = std::make_unique<ScheduleFixture>(0, 100);
    auto& f = *fixture_owner;
    CHECK(f.ledger.submit({1, 1, {1, 1, 1}, Side::buy, {1}, {10}, 0}, f.input.observation.ask,
                          {100}) == Status::ok);
    CHECK(f.ledger.submit({2, 1, {1, 1, 1}, Side::sell, {2}, {10}, 0}, f.input.observation.bid,
                          {100}) == Status::ok);
    CHECK(f.ledger.request_cancel(1) == Status::ok);
    f.charges[0] = {1, {1}, {}, {90}, false, true};
    f.charges[1] = {2, {2}, {}, {}, false, false};
    f.input.charges = {f.charges.data(), 2};
    auto w = std::make_unique<ls::Workspace>();
    ls::Assumptions a{};
    a.resolve_live = true;
    a.resolution_latency = {5};
    auto p = ls::project(f.input, f.ledger, a, *w);
    CHECK(p.status == Status::ok);
    CHECK(p.scenarios[0].inventory.value == 0 && p.scenarios[1].inventory.value == 1 &&
          p.scenarios[2].inventory.value == -2 && p.scenarios[3].inventory.value == -1);
    CHECK(p.worst == 2 && p.scenarios[2].completion.value == 109);
    CHECK(p.scenarios[0].final_cash.value == 2000000000 &&
          p.scenarios[1].final_cash.value == 1999999780 &&
          p.scenarios[2].final_cash.value == 1999999560 &&
          p.scenarios[3].final_cash.value == 1999999560);
    CHECK(f.ledger.account().pending_buy.value == 1 && f.ledger.account().pending_sell.value == 2);
}
void recovery(const std::filesystem::path& base, const char* exe) {
    auto dir = base / ("schedule-" + std::to_string(getpid()));
    std::filesystem::create_directories(dir);
    auto file = dir / "account";
    Time completion{};
    std::uint64_t digest{};
    {
        RiskDriver d(schedule_config(), file);
        seed_schedule(d);
        auto w = std::make_unique<ls::Workspace>();
        auto p = d.core().project_liquidation({}, *w);
        CHECK(p.status == Status::ok);
        completion = p.scenarios[0].completion;
        digest = d.core().digest();
    }
    auto pid = fork();
    CHECK(pid >= 0);
    if (!pid) {
        execl(exe, exe, "read", file.c_str(), static_cast<char*>(nullptr));
        _exit(127);
    }
    int status{};
    CHECK(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    auto j = DurableSession::open(file);
    auto w = std::make_unique<ls::Workspace>();
    auto p = j->engine().project_liquidation({}, *w);
    CHECK(p.status == Status::ok && p.scenarios[0].completion == completion &&
          j->engine().digest() == digest);
}
} // namespace
int main(int argc, char** argv) {
    try {
        const std::string_view g = argc > 1 ? argv[1] : "";
        if (g == "calendar")
            calendar();
        else if (g == "boundary")
            boundary();
        else if (g == "pacing")
            pacing();
        else if (g == "latency")
            latency();
        else if (g == "commitments")
            commitments();
        else if (g == "expiry")
            expiry();
        else if (g == "overflow")
            overflow();
        else if (g == "bounded")
            bounded();
        else if (g == "financial")
            financial();
        else if (g == "runtime")
            runtime();
        else if (g == "late")
            late();
        else if (g == "corners")
            corners();
        else if (g == "recovery" && argc == 3)
            recovery(argv[2], argv[0]);
        else if (g == "read" && argc == 3) {
            auto j = DurableSession::open(argv[2]);
            auto w = std::make_unique<ls::Workspace>();
            CHECK(j->engine().project_liquidation({}, *w).status == Status::ok);
        } else
            throw std::runtime_error("group path");
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
