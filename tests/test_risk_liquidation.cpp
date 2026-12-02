#include "../scenarios/liquidation_fixture.hpp"
#include <iostream>
#include <sys/wait.h>
#include <unistd.h>
using namespace research;
using namespace research::qualification;
namespace rl = research::risk_liquidation;
namespace {
unsigned checks{};
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
void config() {
    auto c = paced_config();
    Pipeline legacy(c);
    CHECK(legacy.terminal_fault() == Status::unsupported);
    auto disabled_risk = PipelineConfig{};
    disabled_risk.risk_control.pacing = {true, {1}};
    Pipeline invalid_legacy(disabled_risk);
    CHECK(invalid_legacy.terminal_fault() == Status::unsupported);
    disabled_risk.risk_control.pacing.enabled = false;
    Pipeline noncanonical_legacy(disabled_risk);
    CHECK(noncanonical_legacy.terminal_fault() == Status::unsupported);
    auto e = std::make_unique<SessionEngine>(c);
    CHECK(e->valid_config());
    auto b = encode_config(c);
    CHECK(b && b.value.size == 647 && b.value.bytes[0] == std::byte{16});
    auto x = decode_config(b.value.view());
    CHECK(x && x.value.risk_control.pacing == c.risk_control.pacing);
    CHECK(encode_config(x.value).value.bytes == b.value.bytes);
    for (std::size_t n = 0; n < b.value.size; ++n)
        CHECK(!decode_config(b.value.view().first(n)));
    for (std::int64_t burst : {0, -1, 5}) {
        auto bad = c;
        bad.risk_control.pacing.burst = {burst};
        CHECK(!encode_config(bad));
        auto core = std::make_unique<SessionEngine>(bad);
        CHECK(!core->valid_config());
    }
    c.risk_control.pacing.enabled = false;
    CHECK(!encode_config(c));
    c.risk_control.pacing = {};
    CHECK(encode_config(c).value.size == 639);
    c.risk_control.enabled = false;
    c.risk_control.pacing = {true, {1}};
    CHECK(!encode_config(c));
}
void exact() {
    rl::Pacer p({true, {2}}, {7});
    CHECK(p.view({0}).status == Status::unavailable);
    CHECK(p.publish({3}, {100}, {0}) == Status::ok);
    CHECK(p.reserve({2}, {0}) == Status::ok);
    auto v = p.view({1});
    CHECK(v.available.value == 0 && v.credit_lo == 3 && v.credit_hi == 0 && v.next_unit.value == 3);
    CHECK(p.reserve({1}, {2}) == Status::infeasible);
    CHECK(p.reserve({1}, {3}) == Status::ok);
    v = p.view({3});
    CHECK(v.credit_lo == 2 && v.available.value == 0 && v.next_unit.value == 5);
    CHECK(p.view({100}).available.value == 2);
    CHECK(p.view({101}).status == Status::stale && p.view({101}).credit_lo == 0);
}
void renewals() {
    rl::Pacer p({true, {2}}, {10});
    CHECK(p.publish({2}, {100}, {0}) == Status::ok);
    CHECK(p.reserve({2}, {0}) == Status::ok);
    CHECK(p.publish({10}, {100}, {2}) == Status::ok);
    CHECK(p.view({2}).credit_lo == 4); // old rate only, no retrospective new volume
    CHECK(p.view({3}).credit_lo == 14);
    CHECK(p.publish({1}, {100}, {3}) == Status::ok);
    CHECK(p.view({3}).credit_lo == 10); // capacity clamps burst
    CHECK(p.reserve({1}, {3}) == Status::ok);
    CHECK(p.publish({1}, {100}, {3}) == Status::ok && p.view({3}).credit_lo == 0);
    CHECK(p.publish({0}, {100}, {4}) == Status::ok &&
          p.view({4}).next_status == Status::infeasible);
    CHECK(p.publish({10}, {100}, {5}) == Status::ok && p.view({5}).credit_lo == 0);
    CHECK(p.view({6}).available.value == 1);
}
void expiry() {
    rl::Pacer p({true, {1}}, {7});
    CHECK(p.publish({1}, {3}, {0}) == Status::ok);
    CHECK(p.reserve({1}, {0}) == Status::ok);
    CHECK(p.view({3}).credit_lo == 3 && p.view({3}).next_status == Status::stale);
    CHECK(p.advance({4}) == Status::ok && p.view({4}).status == Status::stale);
    CHECK(p.publish({1}, {30}, {10}) == Status::ok && p.view({10}).credit_lo == 0);
    CHECK(p.publish({100}, {30}, {9}) == Status::future && p.view({10}).credit_lo == 0);
    CHECK(p.withdraw({11}) == Status::ok);
    CHECK(p.publish({1}, {30}, {20}) == Status::ok && p.view({20}).credit_lo == 0);
    CHECK(p.reserve({1}, {26}) == Status::infeasible && p.reserve({1}, {27}) == Status::ok);
}
void overflow() {
    rl::Pacer p({true, {2}}, {UINT64_MAX});
    CHECK(p.publish({1}, {UINT64_MAX}, {0}) == Status::ok);
    CHECK(p.view({0}).credit_hi == 0 && p.view({0}).credit_lo == UINT64_MAX);
    CHECK(p.reserve({1}, {0}) == Status::ok);
    CHECK(p.ideal_delay({2}, {0}).status == Status::overflow);
    CHECK(p.ideal_delay({1}, {0}).value.value == UINT64_MAX);
    CHECK(p.view({UINT64_MAX}).available.value == 1);
    rl::Pacer high({true, {max_policy_quantity}}, {UINT64_MAX});
    CHECK(high.publish({max_policy_quantity}, {UINT64_MAX}, {0}) == Status::ok);
    CHECK(high.view({0}).credit_hi > 0 && high.view({0}).available.value == max_policy_quantity);
    CHECK(high.reserve({max_policy_quantity}, {0}) == Status::ok);
    CHECK(high.view({UINT64_MAX}).available.value == max_policy_quantity);
    CHECK(high.ideal_delay({-1}, {UINT64_MAX}).status == Status::invalid);
    rl::Pacer late({true, {1}}, {7});
    CHECK(late.publish({1}, {UINT64_MAX}, {UINT64_MAX - 1}) == Status::ok);
    CHECK(late.reserve({1}, {UINT64_MAX - 1}) == Status::ok);
    CHECK(late.view({UINT64_MAX}).next_status == Status::overflow);
}
void projection() {
    rl::Pacer p({true, {1}}, {10});
    CHECK(p.publish({2}, {100}, {0}) == Status::ok);
    auto f = rl::forecast({3}, {2}, {1}, {10}, {99}, false, &p, {0});
    CHECK(f.status == Status::ok && f.steady_duration.value == 15 && f.pacing_delay.value == 10);
    CHECK(!f.steady_within_horizon && f.quota_release_required &&
          f.reason == rl::Reason::quota_release);
    f = rl::forecast({1}, {0}, {0}, {10}, {99}, false, &p, {0});
    CHECK(f.status == Status::infeasible && !f.steady_defined);
    f = rl::forecast({0}, {0}, {0}, {10}, {0}, false, &p, {0});
    CHECK(f.status == Status::ok && f.steady_defined && f.steady_duration.value == 0);
    f = rl::forecast({1}, {2}, {0}, {10}, {5}, true, &p, {0});
    CHECK(f.reason == rl::Reason::live_commitments);
    CHECK(p.reserve({1}, {0}) == Status::ok);
    CHECK(p.publish({2}, {2}, {0}) == Status::ok);
    f = rl::forecast({1}, {2}, {0}, {10}, {5}, false, &p, {0});
    CHECK(f.beyond_validity && f.pacing_delay.value == 5);
    f = rl::forecast({INT64_MAX}, {1}, {0}, {UINT64_MAX}, {0}, false, nullptr, {0});
    CHECK(f.status == Status::overflow);
}
void runtime() {
    RiskDriver d(paced_config());
    d.market(Status::unavailable);
    auto o = d.update();
    CHECK(o.suggested_delta.value == 1 && o.risk_pacing.available.value == 1 &&
          o.decision.target.value == 2);
    o = d.submit(1, 1);
    CHECK(o.risk_pacing.available.value == 0 && o.account.pending_buy.value == 1);
    CHECK(d.core().transmission_status(1, {d.time}) ==
          Status::ok); // credit already spent at reservation
    o = d.fact(EventKind::transmitted, 1);
    CHECK(o.status == Status::ok && o.risk_pacing.available.value == 0);
    CHECK(o.liquidation.live_commitments && o.liquidation.steady_duration.value == 50000);
}
void updates() {
    RiskDriver d(paced_config());
    d.market(Status::unavailable);
    d.update();
    d.submit(1, 1);
    auto o = d.update();
    CHECK(o.risk_pacing.available.value == 0 && o.account.pending_buy.value == 1);
    Event e{};
    e.kind = EventKind::risk_update;
    e.risk_update = risk_publication(d.config, d.quote, 2, {d.time + 2});
    o = d.emit(e, Status::future);
    CHECK(o.risk_pacing.status == Status::unavailable);
    d.fact(EventKind::timer, 0);
    o = d.update();
    CHECK(o.risk_pacing.initialized && o.risk_pacing.available.value == 0 &&
          o.risk_pacing.credit_lo == 0);
}
void facts() {
    RiskDriver d(paced_config());
    d.market(Status::unavailable);
    d.update();
    d.submit(1, 1);
    auto o = d.fact(EventKind::rejected, 1, {d.time + 1});
    CHECK(o.account.pending_buy.value == 0 && o.risk_capacity_used.value == 1 &&
          o.risk_pacing.available.value == 0);
    const auto unit = o.risk_pacing.next_unit.value;
    d.time = unit - 1;
    o = d.fact(EventKind::timer, 0);
    CHECK(o.suggested_delta.value == 1);
    d.submit(2, 1);
    o = d.fact(EventKind::cancel_request, 2);
    const auto id = o.cancel_id;
    o = d.fact(EventKind::cancel_accepted, id, {d.time + 1});
    CHECK(o.account.pending_buy.value == 1 && o.risk_pacing.available.value == 0 &&
          o.generated_cancels == 0);
}
void wakeup() {
    RiskDriver d(paced_config());
    d.market(Status::unavailable);
    d.update();
    auto o = d.submit(1, 1);
    const auto unit = o.risk_pacing.next_unit.value;
    CHECK(d.core().next_wakeup().value.value == unit);
    d.time = unit - 2;
    o = d.fact(EventKind::timer, 0);
    CHECK(o.risk_pacing.available.value == 0);
    o = d.fact(EventKind::timer, 0);
    CHECK(o.risk_pacing.available.value == 1);
}
void oracle() {
    for (std::uint64_t h : {1ULL, 7ULL, 1000ULL})
        for (std::int64_t c : {0, 1, 3, 100})
            for (std::int64_t b : {1, 2, 4})
                for (std::uint64_t t = 0; t <= 50; ++t) {
                    rl::Pacer p({true, {b}}, {h});
                    CHECK(p.publish({c}, {100}, {0}) == Status::ok);
                    const auto seed = std::min(b, c);
                    if (seed)
                        CHECK(p.reserve({seed}, {0}) == Status::ok);
                    auto v = p.view({t});
                    const auto credit = std::min<std::uint64_t>(
                        static_cast<std::uint64_t>(seed) * h, static_cast<std::uint64_t>(c) * t);
                    CHECK(v.credit_hi == 0 && v.credit_lo == credit &&
                          v.available.value == static_cast<std::int64_t>(credit / h));
                }
}
void recovery(const std::filesystem::path& base, const char* app) {
    auto p = base / ("paced-" + std::to_string(getpid()));
    std::filesystem::create_directories(p);
    p /= "account";
    std::uint64_t digest{};
    std::size_t rows{};
    {
        RiskDriver d(paced_config(), p);
        liquidation_cycle(d,
                          [&](const Event&, const EventOutcome&, const SessionEngine&) { ++rows; });
        digest = d.core().digest();
    }
    CHECK(rows == 29);
    auto pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) {
        execl(app, app, "read", p.c_str(), static_cast<char*>(nullptr));
        _exit(127);
    }
    int status{};
    CHECK(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    auto j = DurableSession::open(p);
    CHECK(j->engine().digest() == digest && j->engine().last_outcome().risk_pacing.credit_lo == 0);
}
} // namespace
int main(int argc, char** argv) {
    try {
        const std::string_view g = argc > 1 ? argv[1] : "";
        if (g == "config")
            config();
        else if (g == "exact")
            exact();
        else if (g == "renewals")
            renewals();
        else if (g == "expiry")
            expiry();
        else if (g == "overflow")
            overflow();
        else if (g == "projection")
            projection();
        else if (g == "runtime")
            runtime();
        else if (g == "updates")
            updates();
        else if (g == "facts")
            facts();
        else if (g == "wakeup")
            wakeup();
        else if (g == "oracle")
            oracle();
        else if (g == "recovery" && argc == 3)
            recovery(argv[2], argv[0]);
        else if (g == "read" && argc == 3) {
            auto j = DurableSession::open(argv[2]);
            CHECK(j->engine().last_outcome().risk_version == 6 &&
                  j->engine().last_outcome().risk_pacing.initialized);
        } else
            throw std::runtime_error("group path");
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
