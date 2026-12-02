#include "research/risk_execution.hpp"
#include <cmath>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
using namespace research;
namespace rx = research::risk_execution;
namespace {
unsigned checks{};
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
struct Fixture {
    rx::Config c{};
    Account a{};
    Observation o{{{1, 1, 1}, 1, {1000}, {1000}, Quality::valid, true},
                  {99999990},
                  {100000010},
                  {1000},
                  {1000}};
    Forecast f{o.stamp, {1000}, {1001000}, {1000000}, .003, .000002, .0003, 1};
    risk_budget::Inputs x{o.stamp,   {1000},    {1001000}, {1000000},
                          {5000000}, {1000000}, {5000000}, {110},
                          {1000},    28,        1,         risk_budget::Origin::causal_estimate};
    Permission p{OperationalState::normal, Status::ok, true, true};
    Fixture() {
        a.cash = {2000 * money_scale};
        c.budget.risk_horizon = x.risk_horizon;
        c.budget.liquidation_horizon = x.liquidation_horizon;
        c.budget.input_ttl = {1000000};
        c.budget.max_position = c.budget.max_short = {8};
        c.budget.max_child = {4};
        c.budget.max_notional = {900 * money_scale};
        c.budget.risk_money = {2000000};
        c.budget.stress_loss = {100000000};
        c.policy.target = {0, 200, {8}};
        c.policy.risk = {{8}, {900 * money_scale}, .1};
        c.policy.tracking.max_child = {4};
        c.policy.costs.fee_per_asset = {100};
    }
    rx::Plan plan(Quantity used = {}) const {
        return rx::choose(c, a, f, o, x, {1000}, p, used);
    }
};
void oracle() {
    for (int q = -8; q <= 8; ++q)
        for (int shortcap = 0; shortcap <= 8; ++shortcap)
            for (int budget = 0; budget <= 8; ++budget)
                for (double mu : {-.01, -.001, 0., .001, .01}) {
                    Fixture t;
                    t.a.position = {q};
                    t.c.budget.max_short = {shortcap};
                    t.c.budget.risk_money = {budget * 1000000};
                    t.f.mean_change = mu;
                    auto p = t.plan();
                    CHECK(p.status == Status::ok && !p.fallback);
                    auto best = p.lower.value;
                    const auto score = [&](std::int64_t z) {
                        return z * mu - .0003 * std::abs(z) - .0002 * z * z -
                               .00011 * (std::abs(z - q) + std::abs(z));
                    };
                    for (auto z = p.lower.value; z <= p.upper.value; ++z)
                        if (score(z) > score(best) ||
                            (score(z) == score(best) && (std::abs(z - q) < std::abs(best - q) ||
                                                         (std::abs(z - q) == std::abs(best - q) &&
                                                          std::abs(z) < std::abs(best)))))
                            best = z;
                    CHECK(p.target.value == best);
                    CHECK(std::abs(p.objective - score(best)) < 1e-12);
                }
}
void admission() {
    for (int q = -8; q <= 8; ++q)
        for (int b = 0; b <= 3; ++b)
            for (int s = 0; s <= 3; ++s) {
                Fixture t;
                t.a.position = {q};
                auto buy = reserve_proposal(t.a, Side::buy, {b}, t.o.ask, {100});
                CHECK(buy);
                auto sell = reserve_proposal(buy.value, Side::sell, {s}, t.o.bid, {100});
                CHECK(sell);
                t.a = sell.value;
                auto plan = t.plan();
                CHECK(plan.status == Status::ok);
                if (plan.suggested.value) {
                    auto a = rx::admit(t.c, t.a, t.o, t.x, {1000}, t.p,
                                       plan.suggested.value > 0 ? Side::buy : Side::sell,
                                       {std::abs(plan.suggested.value)});
                    CHECK(a.status == Status::ok);
                }
                // Admission sizes form a feasible prefix on each side for this fixed snapshot.
                for (auto side : {Side::buy, Side::sell}) {
                    bool failed = false;
                    for (int n = 1; n <= 4; ++n) {
                        auto a = rx::admit(t.c, t.a, t.o, t.x, {1000}, t.p, side, {n});
                        if (a.status != Status::ok)
                            failed = true;
                        else
                            CHECK(!failed);
                    }
                }
            }
    Fixture t;
    t.x.liquidation_cost = {109};
    CHECK(t.plan().status == Status::incompatible);
    t = Fixture{};
    t.c.policy.selection.variant = DecisionVariant::without_costs;
    CHECK(t.plan().status == Status::unsupported);
}
void reduction() {
    Fixture t;
    t.a.position = {8};
    t.f.mean_change = -.003;
    t.c.budget.leverage_ppm = t.c.budget.concentration_ppm = 100000;
    t.c.budget.risk_money = {0};
    auto p = t.plan();
    CHECK(p.status == Status::ok && p.target.value == 0 && p.suggested.value < 0);
    auto a = rx::admit(t.c, t.a, t.o, t.x, {1000}, t.p, Side::sell, {4});
    CHECK(a.status == Status::ok && a.reducing && a.frozen_reference);
    CHECK(rx::admit(t.c, t.a, t.o, t.x, {1000}, t.p, Side::buy, {1}).status == Status::infeasible);
    auto extra = reserve_proposal(t.a, Side::sell, {7}, t.o.bid, {100});
    CHECK(extra);
    CHECK(rx::admit(t.c, extra.value, t.o, t.x, {1000}, t.p, Side::sell, {2}).status ==
          Status::infeasible);
    t = Fixture{};
    t.a.position = {3};
    t.c.policy.step = {2};
    t.c.budget.risk_money = {0};
    t.f.mean_change = -.003;
    p = t.plan();
    CHECK(p.status == Status::ok && p.fallback && p.target.value == 1 && p.suggested.value == -2);
    t.a.position = {1};
    p = t.plan();
    CHECK(p.status == Status::infeasible && p.suggested.value == 0);
    t = Fixture{};
    t.a.position = {8};
    t.f.mean_change = -.003;
    t.x.market_volume = {0};
    p = t.plan();
    CHECK(p.status == Status::ok && p.suggested.value == 0);
    t = Fixture{};
    t.a.position = {8};
    t.f.mean_change = -.003;
    t.p.may_increase = false;
    CHECK(t.plan().suggested.value < 0);
    t.p.may_reduce = false;
    CHECK(t.plan().suggested.value == 0);
    t = Fixture{};
    t.a.position = {8};
    t.f.mean_change = -.003;
    t.c.budget.risk_money = {0};
    t.c.policy.risk.max_top_participation = 0;
    CHECK(t.plan().status == Status::ok && t.plan().suggested.value == 0);
    t.c.policy.risk.max_top_participation = .001;
    CHECK(t.plan().suggested.value == -1);
    t = Fixture{};
    t.a.position = {3};
    t.c.policy.step = {2};
    t.c.policy.risk.max_position = {0};
    t.f.mean_change = -.003;
    p = t.plan();
    CHECK(p.status == Status::ok && p.fallback && p.target.value == 1 && p.suggested.value == -2);
}
void lifecycle() {
    Fixture t;
    auto session = std::make_unique<rx::Session>(t.c, t.a.cash);
    CHECK(session->update(t.o, t.f, t.x, t.p, {1000}) == Status::ok);
    auto r = session->reserve({2}, {1000});
    CHECK(r && session->account().pending_buy.value == 2);
    CHECK(session->transmit(r.value.id, {1000}) == Status::ok);
    CHECK(session->transmit(r.value.id, {1000}) == Status::duplicate);
    CHECK(session->request_cancel(r.value.id, {1001}) == Status::ok);
    CHECK(session->cancel_ack(r.value.id, {1001}, {1002}) == Status::ok);
    CHECK(session->account().pending_buy.value == 2);
    Fill fill{1, r.value.id, t.c.budget.identity, {1}, t.o.ask, {100}, {1000}, {1003}};
    CHECK(session->fill(fill) == Status::ok);
    CHECK(session->account().position.value == 1 && session->account().pending_buy.value == 1);
    CHECK(session->fill(fill) == Status::duplicate);
    OrderClosure close{1, t.c.closure_source, r.value.id, t.c.budget.identity, {1}, {1001}, {1004}};
    CHECK(session->close(close) == Status::ok && session->account().pending_buy.value == 0);
    CHECK(session->capacity_used({1004}).value == 2);
    Fill late{2, r.value.id, t.c.budget.identity, {1}, t.o.ask, {100}, {1001}, {1005}};
    CHECK(session->fill(late) == Status::ok && session->account().position.value == 2);
    CHECK(session->account().cash.value == t.a.cash.value - 2 * t.o.ask.value - 200);
    CHECK(session->capacity_used({1005}).value == 2);
    // Actual fills remain booked when the risk snapshot has expired.
    t = Fixture{};
    session = std::make_unique<rx::Session>(t.c, t.a.cash);
    CHECK(session->update(t.o, t.f, t.x, t.p, {1000}) == Status::ok);
    r = session->reserve({2}, {1000});
    CHECK(r);
    fill = {1, r.value.id, t.c.budget.identity, {1}, t.o.ask, {100}, {1000}, {1001001}};
    CHECK(session->fill(fill) == Status::ok && session->account().position.value == 1 &&
          session->plan().status == Status::stale);
}
void expiry() {
    Fixture t;
    auto s = std::make_unique<rx::Session>(t.c, t.a.cash);
    CHECK(s->update(t.o, t.f, t.x, t.p, {1000}) == Status::ok);
    auto r = s->reserve({2}, {1000});
    CHECK(r);
    CHECK(s->tick({1001001}) == Status::stale);
    CHECK(s->order(r.value.id)->state == OrderState::cancel_pending &&
          s->account().pending_buy.value == 2);
    CHECK(s->transmit(r.value.id, {1001001}) != Status::ok);
    s = std::make_unique<rx::Session>(t.c, t.a.cash);
    CHECK(s->update(t.o, t.f, t.x, t.p, {1000}) == Status::ok);
    r = s->reserve({2}, {1000});
    CHECK(r);
    CHECK(s->update(t.o, t.f, t.x, t.p, {1000}) == Status::ok);
    CHECK(s->transmit(r.value.id, {1000}) == Status::stale);
    CHECK(s->account().pending_buy.value == 2);
    // A new forecast never renews the original order's expiration.
    s = std::make_unique<rx::Session>(t.c, t.a.cash);
    CHECK(s->update(t.o, t.f, t.x, t.p, {1000}) == Status::ok);
    r = s->reserve({2}, {1000});
    CHECK(r);
    CHECK(s->transmit(r.value.id, {1000}) == Status::ok);
    CHECK(s->transmission_deadline(r.value.id).value.value == 1001000);
    auto o = t.o;
    o.stamp.sequence = 2;
    o.stamp.available = o.stamp.exchange = {1001000};
    auto f = t.f;
    f.basis = o.stamp;
    f.available = o.stamp.available;
    f.valid_until = {2001000};
    auto x = t.x;
    x.basis = o.stamp;
    x.available = o.stamp.available;
    x.valid_until = {2001000};
    CHECK(s->update(o, f, x, t.p, {1001000}) == Status::ok);
    CHECK(s->order(r.value.id)->state == OrderState::submitted);
    CHECK(s->tick({1001001}) == Status::ok);
    CHECK(s->order(r.value.id)->state == OrderState::cancel_pending &&
          s->account().pending_buy.value == 2);
    // Rejected future publications are not queued for activation by a timer.
    s = std::make_unique<rx::Session>(t.c, t.a.cash);
    auto future = t.o;
    future.stamp.available = future.stamp.exchange = {2000};
    auto ff = t.f;
    ff.basis = future.stamp;
    ff.available = {2000};
    ff.valid_until = {1002000};
    auto xx = t.x;
    xx.basis = future.stamp;
    xx.available = {2000};
    xx.valid_until = {1002000};
    CHECK(s->update(future, ff, xx, t.p, {1000}) == Status::future);
    CHECK(s->tick({2000}) == Status::unavailable);
    CHECK(s->reserve({1}, {2000}).status == Status::unavailable);
    CHECK(s->update(future, ff, xx, t.p, {2000}) == Status::ok);
    CHECK(s->plan().suggested.value > 0);
}
void quota() {
    Fixture t;
    t.x.market_volume = {20};
    auto s = std::make_unique<rx::Session>(t.c, t.a.cash);
    CHECK(s->update(t.o, t.f, t.x, t.p, {1000}) == Status::ok);
    auto r = s->reserve({2}, {1000});
    CHECK(r);
    CHECK(s->reject(r.value.id, {1001}) == Status::ok && s->account().pending_buy.value == 0);
    CHECK(s->capacity_used({5001001}).value == 2 && s->capacity_used({5001002}).value == 0);
    CHECK(s->update(t.o, t.f, t.x, t.p, {1001}) == Status::ok && s->plan().suggested.value == 0);
    s = std::make_unique<rx::Session>(t.c, t.a.cash);
    CHECK(s->update(t.o, t.f, t.x, t.p, {1000}) == Status::ok);
    r = s->reserve({2}, {1000});
    CHECK(r);
    CHECK(s->capacity_used({99999999}).value == 2);
    t.x.market_volume = {0};
    CHECK(s->update(t.o, t.f, t.x, t.p, {1000}) == Status::ok);
    CHECK(s->order(r.value.id)->state == OrderState::cancel_pending &&
          s->account().pending_buy.value == 2);
    // Retained IDs and a fixed order table: no silent eviction after fills.
    t = Fixture{};
    t.x.market_volume = {1000000};
    s = std::make_unique<rx::Session>(t.c, t.a.cash);
    for (unsigned n = 1; n <= 256; ++n) {
        auto o = t.o;
        o.stamp.sequence = n + 1;
        o.stamp.available = o.stamp.exchange = {1000 + 10 * n};
        auto f = t.f;
        f.basis = o.stamp;
        f.available = o.stamp.available;
        f.valid_until = {o.stamp.available.value + 1000000};
        f.mean_change = n % 2 ? .003 : -.003;
        auto x = t.x;
        x.basis = o.stamp;
        x.available = o.stamp.available;
        x.valid_until = f.valid_until;
        CHECK(s->update(o, f, x, t.p, o.stamp.available) == Status::ok);
        auto req = s->reserve({n % 2 ? 1 : -1}, o.stamp.available);
        CHECK(req);
        CHECK(s->fill({n,
                       req.value.id,
                       t.c.budget.identity,
                       {1},
                       n % 2 ? o.ask : o.bid,
                       {100},
                       o.stamp.available,
                       o.stamp.available}) == Status::ok);
    }
    auto o = t.o;
    o.stamp.sequence = 258;
    o.stamp.available = o.stamp.exchange = {4000};
    auto f = t.f;
    f.basis = o.stamp;
    f.available = {4000};
    f.valid_until = {1004000};
    auto x = t.x;
    x.basis = o.stamp;
    x.available = {4000};
    x.valid_until = {1004000};
    CHECK(s->update(o, f, x, t.p, {4000}) == Status::ok);
    CHECK(s->reserve({1}, {4000}).status == Status::capacity);
    CHECK(s->account().fill_count == 256 && s->account().pending_buy.value == 0);
}
void estimator() {
    Fixture t;
    risk_estimator::Config c{};
    c.cadence = {100};
    c.risk_horizon = t.x.risk_horizon;
    c.liquidation_horizon = t.x.liquidation_horizon;
    c.ttl = {1000000};
    c.minimum_returns = 2;
    c.window = 4;
    c.fee_per_asset = {100};
    risk_estimator::Estimator estimator(c);
    CHECK(estimator.restart(t.o, {1000}) == Status::ok);
    auto s = std::make_unique<rx::Session>(t.c, t.a.cash);
    for (unsigned n = 1; n <= 6; ++n) {
        auto o = t.o;
        o.stamp.sequence = n + 1;
        o.stamp.available = o.stamp.exchange = {1000 + 100 * n};
        o.bid.value += 10 * n;
        o.ask.value += 10 * n;
        CHECK(estimator.push({o, {o.stamp.available.value - 100}, {10}, true}, o.stamp.available) ==
              Status::ok);
        auto e = estimator.read(o.stamp.available);
        if (n >= 2) {
            auto f = t.f;
            f.basis = o.stamp;
            f.available = o.stamp.available;
            f.valid_until = {o.stamp.available.value + 1000000};
            CHECK(s->update(o, f, e.inputs, t.p, o.stamp.available) == Status::ok);
            if (s->plan().suggested.value > 0) {
                auto r = s->reserve({1}, o.stamp.available);
                CHECK(r);
                CHECK(s->transmit(r.value.id, o.stamp.available) == Status::ok);
                CHECK(s->fill({n,
                               r.value.id,
                               t.c.budget.identity,
                               {1},
                               o.ask,
                               {100},
                               o.stamp.available,
                               o.stamp.available}) == Status::ok);
            }
        }
    }
    CHECK(s->account().fill_count > 0);
}
void invariance() {
    for (auto scale : {1LL, 10LL, 1000LL}) {
        Fixture t;
        t.o.bid.value *= scale;
        t.o.ask.value *= scale;
        t.a.cash.value *= scale;
        t.c.budget.max_notional.value *= scale;
        t.c.budget.risk_money.value *= scale;
        t.c.budget.stress_loss.value *= scale;
        t.c.policy.risk.max_notional.value *= scale;
        t.x.sigma_h.value *= scale;
        t.x.stress_move.value *= scale;
        t.x.liquidation_cost.value *= scale;
        t.c.policy.costs.fee_per_asset.value *= scale;
        t.f.mean_change *= scale;
        t.f.ambiguity *= scale;
        t.f.variance *= scale * scale;
        t.c.policy.target.risk_aversion /= scale;
        auto p = t.plan();
        CHECK(p.status == Status::ok && p.target.value == 2 && p.suggested.value == 2);
    }
}
} // namespace
int main(int argc, char** argv) {
    try {
        std::string g = argc == 2 ? argv[1] : "";
        if (g == "oracle")
            oracle();
        else if (g == "admission")
            admission();
        else if (g == "reduction")
            reduction();
        else if (g == "lifecycle")
            lifecycle();
        else if (g == "expiry")
            expiry();
        else if (g == "quota")
            quota();
        else if (g == "estimator")
            estimator();
        else if (g == "invariance")
            invariance();
        else
            throw std::invalid_argument("group");
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
