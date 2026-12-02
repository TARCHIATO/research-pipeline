#include "../scenarios/closeout_fixture.hpp"
#include "../scenarios/risk_runtime_fixture.hpp"
#include <iostream>
using namespace research;
using namespace research::qualification;
namespace na = research::native_actor;
namespace ns = research::native_scenario;
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) +                                   \
                                     " line=" + std::to_string(__LINE__));                         \
    } while (false)
struct Trace {
    bool good{true};
    std::uint64_t closeout_records{}, exits{};
    static void observe(void* p, const na::Record& r) noexcept {
        auto& t = *static_cast<Trace*>(p);
        if (r.kind == na::Kind::closeout) {
            ++t.closeout_records;
            t.good = t.good && r.state.closeout_started;
        }
        if (r.kind == na::Kind::submit && r.quote.segment == ns::Segment::liquidation) {
            ++t.exits;
            const auto pos = r.state.position.value;
            t.good = t.good && pos &&
                     ((pos > 0 && r.side == Side::sell) || (pos < 0 && r.side == Side::buy)) &&
                     r.quantity.value <= std::abs(pos);
        }
        if (r.kind == na::Kind::handoff && r.quote.segment == ns::Segment::liquidation)
            t.good = t.good &&
                     r.at.value + 100000000 <
                         1000000000 + static_cast<std::uint64_t>(ns::total) * ns::cadence + 205 &&
                     r.at.value <= r.valid_until.value;
    }
};

void core_boundary() {
    auto c = risk_config();
    c.order_latency = {10};
    c.native_control = {true, 6, {1000000}, {1}};
    c.closeout = {true, {1010}, {1100}};
    RiskDriver d(c);
    d.market(Status::unavailable);
    d.update();
    const auto vote = [&](std::int64_t delta) {
        Event e{};
        e.kind = EventKind::native_control;
        e.native = {d.core().native_counter() + 1,
                    6,
                    c.identity,
                    d.core().sequence(),
                    d.quote.stamp.sequence,
                    d.core().last_outcome().decision.id,
                    {1000000},
                    {delta},
                    Status::ok};
        return d.emit(e);
    };
    CHECK(vote(2).permission.may_increase);
    d.submit(1, 2);
    d.fact(EventKind::transmitted, 1);
    d.fact(EventKind::accepted, 1, {d.time + 1});
    Event fill{};
    fill.kind = EventKind::fill;
    fill.fill = {1, 1, c.identity, {2}, d.quote.ask, {200}, {d.time + 1}, {d.time + 1}};
    d.emit(fill);
    CHECK(d.core().account().position.value == 2);
    d.time = 1008;
    CHECK(d.fact(EventKind::timer, 0).permission.may_increase);
    auto o = d.fact(EventKind::timer, 0);
    CHECK(!o.permission.may_increase && o.decision.target.value == 0 &&
          o.target_policy.reason == TargetReason::scheduled_closeout_override &&
          o.target_policy.candidate.value == 2);
    CHECK(vote(-2).permission.may_reduce);
    const auto id = d.core().last_outcome().decision.id;
    o = d.fact(EventKind::timer, 0);
    CHECK(o.decision.id == id);
    d.submit(2, -2);
    CHECK(d.core().transmission_deadline(2).value.value == 1089);
    CHECK(d.core().transmission_status(2, {1089}) == Status::ok &&
          d.core().transmission_status(2, {1090}) == Status::stale);
    CHECK(d.core().next_wakeup().value.value == 1090);
    d.time = 1099;
    o = d.fact(EventKind::timer, 0);
    CHECK(!o.permission.may_increase && !o.permission.may_reduce && o.decision.id == id &&
          o.account.position.value == 2 && o.account.pending_sell.value == 2);
    d.time = 1100;
    o = d.fact(EventKind::timer, 0);
    CHECK(!o.permission.may_increase && !o.permission.may_reduce);
}
int main(int argc, char** argv) {
    try {
        if (argc != 2)
            return 2;
        std::string g = argv[1];
        auto c = closeout_config();
        auto source = na::source_profile(c);
        auto schedule = source.account.closeout;
        if (g == "config") {
            CHECK(Pipeline(source.account).terminal_fault() == Status::unsupported);
            auto old = PipelineConfig{};
            old.closeout.begin = {1};
            CHECK(Pipeline(old).terminal_fault() == Status::unsupported);
            CHECK(valid_closeout(schedule, source.account.order_latency));
            for (unsigned k = 0; k < 5; ++k) {
                auto bad = source.account;
                if (k == 0)
                    bad.closeout.begin = {0};
                if (k == 1)
                    bad.closeout.deadline = bad.closeout.begin;
                if (k == 2)
                    bad.closeout.enabled = false;
                if (k == 3)
                    bad.native_control.required = false;
                if (k == 4)
                    bad.risk_control.enabled = false;
                CHECK(!encode_config(bad));
                CHECK(!SessionEngine(bad).valid_config());
            }
        } else if (g == "schedule") {
            core_boundary();
            CHECK(!closeout_active(schedule, {schedule.begin.value - 1}) &&
                  closeout_active(schedule, schedule.begin) &&
                  closeout_active(schedule, schedule.deadline));
        } else if (g == "deadline") {
            core_boundary();
            auto t = closeout_handoff_deadline(schedule, source.account.order_latency);
            CHECK(t && t.value.value + 100000000 == schedule.deadline.value - 1);
            CHECK(!closeout_handoff_deadline({}, source.account.order_latency));
        } else if (g == "codec" || g == "canonical" || g == "wrapper") {
            auto x = encode_config(source.account);
            CHECK(x && x.value.bytes[0] == std::byte{19});
            auto y = decode_config(x.value.view());
            CHECK(y && y.value.closeout == schedule &&
                  encode_config(y.value).value.bytes == x.value.bytes);
            auto z = encode_source_config(source);
            CHECK(z);
            auto back = decode_source_config(z.value.view());
            CHECK(back && back.value.account.closeout == schedule);
            if (g == "canonical")
                for (std::size_t n = 0; n < x.value.size; ++n)
                    CHECK(!decode_config(x.value.view().first(n)));
            if (g == "wrapper") {
                auto bad = x.value;
                bad.bytes[6] = std::byte{19};
                CHECK(!decode_config(bad.view()));
                auto alias = x.value;
                alias.bytes[0] = std::byte{18};
                CHECK(!decode_config(alias.view()));
            }
        } else if (g == "legacy" || g == "disabled") {
            c.liquidate = false;
            auto a = na::source_profile(c);
            auto wire = encode_config(a.account);
            CHECK(wire && wire.value.bytes[0] == std::byte{18} && !a.account.closeout.enabled);
            auto decoded = decode_config(wire.value.view());
            CHECK(decoded && decoded.value.closeout == CloseoutConfig{});
            a.account.closeout.begin = {1};
            CHECK(!encode_config(a.account));
        } else if (g == "replay") {
            na::Actor a(c), b(c);
            CloseoutQuotes quotes;
            for (unsigned n = 0; n < 128; ++n) {
                auto q = quotes.next();
                CHECK(a.step(q) == Status::ok && b.step(q) == Status::ok &&
                      a.engine().digest() == b.engine().digest());
            }
        } else if (g == "long" || g == "short" || g == "blocked" || g == "native" || g == "zero") {
            auto kind = g == "short"     ? ExitCase::short_position
                        : g == "blocked" ? ExitCase::blocked_bid
                                         : ExitCase::long_position;
            c = closeout_config(kind);
            if (g == "native") {
                c.policy = na::Policy::tracking;
                c.forecast = {};
            }
            if (g == "zero") {
                c.policy = na::Policy::cash;
                c.forecast = {};
            }
            Trace trace;
            na::Actor actor(c, Trace::observe, &trace);
            CloseoutQuotes quotes(kind);
            for (unsigned n = 0; n < ns::total; ++n) {
                auto q = quotes.next();
                CHECK(actor.step(q) == Status::ok);
                if (q.segment == ns::Segment::liquidation)
                    CHECK(!actor.engine().last_outcome().permission.may_increase);
            }
            auto v = actor.finish();
            CHECK(trace.good && trace.closeout_records == 1 && v.closeout_started &&
                  v.fault == Status::ok && !v.pending_buy.value && !v.pending_sell.value);
            if (g == "blocked")
                CHECK(v.closeout_entry.value == 8 && v.position.value == 8 && v.censored &&
                      !v.liquidation_submits);
            else if (g == "zero")
                CHECK(!v.closeout_entry.value && !v.submits && !v.position.value && !v.censored);
            else
                CHECK(std::abs(v.closeout_entry.value) == 8 && v.position.value == 0 &&
                      !v.censored && v.liquidation_submits >= 2 &&
                      v.liquidation_settlements == v.liquidation_submits &&
                      trace.exits == v.liquidation_submits);
        } else
            return 2;
        std::cout << g << " passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
