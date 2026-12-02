#include "research/risk_budget.hpp"
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
using namespace research;
namespace rb = research::risk_budget;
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
    rb::Budget b{};
    Account a{};
    Observation o{{{1, 1, 1}, 10, {1000}, {1000}, Quality::valid, true},
                  {100000000},
                  {100000000},
                  {1000},
                  {1000}};
    rb::Inputs x{o.stamp,
                 {1000},
                 {2000},
                 b.risk_horizon,
                 b.liquidation_horizon,
                 {1000000},
                 {2000000},
                 {100000},
                 {1000},
                 9,
                 1,
                 rb::Origin::declared_scenario};
    Fixture() {
        a.cash = {1000 * money_scale};
    }
    rb::Assessment run(Time t = {1000}) const {
        return rb::assess(b, a, o, x, t);
    }
};
void contract() {
    rb::Budget b{};
    CHECK(rb::validate(b) == Status::ok);
    auto l = rb::static_limits(b);
    CHECK(l && l.value.capital.enabled);
    CHECK(l.value.risk.max_position == b.max_position && l.value.capital.max_short == b.max_short);
    CHECK(l.value.risk.max_top_participation == .1 && l.value.tracking.max_child == b.max_child);
    for (unsigned n = 0; n < 17; ++n) {
        auto bad = b;
        switch (n) {
        case 0:
            bad.id = 0;
            break;
        case 1:
            bad.version = 0;
            break;
        case 2:
            bad.identity.instrument = 0;
            break;
        case 3:
            bad.risk_horizon = {0};
            break;
        case 4:
            bad.liquidation_horizon = {0};
            break;
        case 5:
            bad.input_ttl = {0};
            break;
        case 6:
            bad.risk_money = {-1};
            break;
        case 7:
            bad.stress_loss = {-1};
            break;
        case 8:
            bad.max_notional = {-1};
            break;
        case 9:
            bad.leverage_ppm = 0;
            break;
        case 10:
            bad.concentration_ppm = bad.leverage_ppm + 1;
            break;
        case 11:
            bad.top_participation_ppm = 1000001;
            break;
        case 12:
            bad.volume_participation_ppm = 1000001;
            break;
        case 13:
            bad.max_short = {51};
            break;
        case 14:
            bad.max_child = {0};
            break;
        case 15:
            bad.max_cash_debt = {-1};
            break;
        default:
            bad.capital_stress_ppm = 1000000;
            break;
        }
        CHECK(rb::validate(bad) == Status::invalid && !rb::static_limits(bad) && !rb::encode(bad));
    }
    b.risk_money = {0};
    b.stress_loss = {0};
    b.max_position = {0};
    b.max_short = {0};
    b.concentration_ppm = 0;
    b.volume_participation_ppm = 0;
    CHECK(rb::validate(b) == Status::ok);
}
void codec() {
    const rb::Budget b{};
    auto e = rb::encode(b);
    CHECK(e && e.value.size() == 156);
    auto d = rb::decode(e.value);
    CHECK(d && d.value == b);
    for (std::size_t n = 0; n < e.value.size(); ++n)
        CHECK(!rb::decode({e.value.data(), n}));
    auto extra = std::array<std::byte, 157>{};
    CHECK(!rb::decode(extra));
    for (std::size_t n = 0; n < 12; ++n) {
        auto bad = e.value;
        bad[n] ^= std::byte{255};
        CHECK(!rb::decode(bad));
    }
    for (auto n : {0ULL, 1ULL, UINT64_MAX}) {
        auto x = b;
        x.id = n;
        auto r = rb::encode(x);
        CHECK((n != 0) == static_cast<bool>(r));
        if (r)
            CHECK(rb::decode(r.value).value == x);
    }
    auto x = b;
    x.risk_money = {INT64_MAX};
    x.max_cash_debt = {INT64_MAX};
    CHECK(rb::decode(rb::encode(x).value).value == x);
}
void limits() {
    Fixture f;
    auto s = f.run();
    CHECK(s.status == Status::ok && s.upper.value == 10 && s.lower.value == -10);
    CHECK(s.capital_basis.value == 1000000000 && (s.long_active & rb::leverage));
    f.b.concentration_ppm = 500000;
    s = f.run();
    CHECK(s.upper.value == 5 && s.long_active == rb::concentration);
    f.b.risk_money = {2000000};
    s = f.run();
    CHECK(s.upper.value == 2 && s.long_active == rb::volatility);
    f.b.stress_loss = {2100000};
    s = f.run();
    CHECK(s.upper.value == 1 && s.long_active == rb::stress);
    f.x.market_volume = {0};
    s = f.run();
    CHECK(s.status == Status::ok && s.upper.value == 0 && s.child_limit.value == 0);
    f = Fixture{};
    f.b.max_short = {3};
    s = f.run();
    CHECK(s.lower.value == -3 && s.upper.value == 10 && (s.short_active & rb::borrow));
    f.b.top_participation_ppm = 0;
    s = f.run();
    CHECK(s.upper.value == 10); // instantaneous top cap is a separate legacy limit
    f.b.max_notional = {99999999};
    s = f.run();
    CHECK(s.upper.value == 0 && (s.long_active & rb::notional));
}
void causality() {
    Fixture f;
    CHECK(f.run({999}).status == Status::future);
    CHECK(f.run({2000}).status == Status::ok && f.run({2001}).status == Status::stale);
    f.b.input_ttl = {100};
    CHECK(f.run({1100}).status == Status::ok && f.run({1101}).status == Status::stale);
    f = Fixture{};
    f.x.available = {1500};
    CHECK(f.run().status == Status::future);
    f.x.available = {999};
    CHECK(f.run().status == Status::invalid);
    f = Fixture{};
    f.x.basis.identity.generation = 2;
    CHECK(f.run().status == Status::incompatible);
    f = Fixture{};
    f.x.risk_horizon.value++;
    CHECK(f.run().status == Status::incompatible);
    f = Fixture{};
    f.x.liquidation_horizon.value++;
    CHECK(f.run().status == Status::incompatible);
    f = Fixture{};
    f.x.basis.sequence++;
    CHECK(f.run().status == Status::invalid);
    f = Fixture{};
    f.o.stamp.quality = Quality::degraded;
    CHECK(f.run().status == Status::unavailable);
    f = Fixture{};
    f.x.sigma_h = {0};
    CHECK(f.run().status == Status::invalid);
    f = Fixture{};
    f.x.source = 0;
    CHECK(f.run().status == Status::invalid);
    f = Fixture{};
    f.x.origin = static_cast<rb::Origin>(255);
    CHECK(f.run().status == Status::invalid);
    f = Fixture{};
    f.x.stress_move = {INT64_MAX};
    CHECK(f.run().status == Status::overflow);
    f = Fixture{};
    f.x.basis.available = {0};
    f.x.available = {1000};
    f.b.input_ttl = {999};
    CHECK(f.run().status == Status::stale);
}
void accounts() {
    for (int q = -12; q <= 12; ++q)
        for (int buy = 0; buy < 4; ++buy)
            for (int sell = 0; sell < 4; ++sell) {
                Fixture f;
                f.a.position = {q};
                f.a.cash = {10000 * money_scale};
                auto b = reserve_proposal(f.a, Side::buy, {buy}, f.o.ask, {100});
                CHECK(b);
                auto a = reserve_proposal(b.value, Side::sell, {sell}, f.o.bid, {100});
                CHECK(a);
                f.a = a.value;
                const auto before = f.a;
                auto s = f.run();
                CHECK(s.status == Status::ok);
                CHECK(s.committed_lower.value == q - sell && s.committed_upper.value == q + buy);
                CHECK(s.worst_absolute.value == std::max(std::abs(q - sell), std::abs(q + buy)));
                CHECK(s.notional_used.value == s.worst_absolute.value * 100000000);
                CHECK(s.risk_used.value == s.worst_absolute.value * 1000000);
                CHECK(s.stress_used.value == s.worst_absolute.value * 2100000);
                CHECK(f.a.pending_buy == before.pending_buy &&
                      f.a.pending_sell == before.pending_sell);
            }
    Fixture f;
    f.a.cash = {0};
    auto s = f.run();
    CHECK(s.status == Status::infeasible && s.breached == rb::capital);
    f = Fixture{};
    f.a.pending_buy = {1};
    CHECK(f.run().status == Status::unavailable);
    f = Fixture{};
    f.a.position = {INT64_MIN};
    CHECK(f.run().status == Status::overflow);
    // A huge non-binding monetary cap must not be reported as binding at
    // max_policy_quantity.
    f = Fixture{};
    f.b.max_position = {max_policy_quantity};
    f.b.max_short = {max_policy_quantity};
    f.b.capital_stress_ppm = 0;
    f.a.cash = {INT64_MAX / 2};
    f.o.bid = f.o.ask = {1};
    f.x.sigma_h = {1};
    f.x.stress_move = {1};
    f.x.liquidation_cost = {0};
    f.x.market_volume = {INT64_MAX};
    f.b.risk_money = f.b.stress_loss = f.b.max_notional = {INT64_MAX};
    f.b.leverage_ppm = f.b.concentration_ppm = 100000000;
    s = f.run();
    CHECK(s.status == Status::ok && s.upper.value == max_policy_quantity);
    CHECK(s.long_active == rb::position && s.caps[2].value == INT64_MAX);
}
void invariance() {
    for (auto scale : {1LL, 10LL, 1000LL})
        for (int q = -8; q <= 8; ++q) {
            Fixture f;
            f.a.position = {q};
            auto original = f.run();
            f.a.cash.value *= scale;
            f.o.bid.value *= scale;
            f.o.ask.value *= scale;
            f.b.risk_money.value *= scale;
            f.b.stress_loss.value *= scale;
            f.b.max_notional.value *= scale;
            f.x.sigma_h.value *= scale;
            f.x.stress_move.value *= scale;
            f.x.liquidation_cost.value *= scale;
            auto s = f.run();
            CHECK(s.status == original.status && s.lower == original.lower &&
                  s.upper == original.upper);
            CHECK(s.long_active == original.long_active && s.breached == original.breached);
            CHECK(s.risk_used.value == original.risk_used.value * scale);
        }
}
} // namespace
int main(int argc, char** argv) {
    try {
        const std::string group = argc == 2 ? argv[1] : "";
        if (group == "contract")
            contract();
        else if (group == "codec")
            codec();
        else if (group == "limits")
            limits();
        else if (group == "causality")
            causality();
        else if (group == "accounts")
            accounts();
        else if (group == "invariance")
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
