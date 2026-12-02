#include "research/cost_policy.hpp"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>
namespace {
using namespace research;
std::uint64_t checks{};
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
const Permission normal{OperationalState::normal, Status::ok, true, true};
Observation quote() {
    return {{{1, 1, 1}, 1, {1000}, {1000}, Quality::valid, true},
            {100000000},
            {100000000},
            {1000},
            {1000}};
}
Forecast forecast() {
    auto o = quote();
    return {o.stamp, {1000}, {1100}, {1000000000}, .1, .03, .01, 1};
}
CostPolicyConfig config() {
    CostPolicyConfig c{};
    c.target = {.02, .5, {7}};
    c.risk = {{50}, {100000 * money_scale}, 1};
    c.tracking.max_child = {4};
    return c;
}
void oracle() {
    auto o = quote();
    auto f = forecast();
    auto c = config();
    Account a{};
    for (int mu = -10; mu <= 10; ++mu)
        for (int q0 = -9; q0 <= 9; ++q0)
            for (int step = 1; step <= 4; ++step)
                for (int variant = 0; variant < 6; ++variant) {
                    a.position = {q0};
                    f.mean_change = static_cast<double>(mu) * .017;
                    f.variance = variant == 0 ? 0 : variant == 1 ? 1e-300 : .03;
                    c = config();
                    c.step = {step};
                    c.tracking.max_child = {step * 2};
                    c.costs.buy_entry_extra = variant == 2 ? .03 : 0;
                    c.costs.sell_entry_extra = variant == 3 ? .04 : 0;
                    c.costs.sell_exit_extra = variant == 4 ? .025 : 0;
                    c.costs.short_borrow_per_asset_second = variant == 5 ? .1 : 0;
                    const auto out = cost_decision(a, f, o, {1000}, normal, c);
                    CHECK(out.status == Status::ok);
                    const auto score = [&](int q) {
                        const double x = q, d = q - q0;
                        const double cost =
                            (d > 0 ? d : 0) * (.02 + c.costs.buy_entry_extra) +
                            (d < 0 ? -d : 0) * (.02 + c.costs.sell_entry_extra) +
                            (q > 0 ? q : 0) * c.costs.sell_exit_extra +
                            (q < 0 ? -q : 0) * c.costs.short_borrow_per_asset_second;
                        return x * f.mean_change - .01 * std::abs(x) -
                               .5 * .5 * f.variance * x * x - cost;
                    };
                    const auto chosen = out.policy.target.value;
                    CHECK((chosen - q0) % step == 0 && chosen >= -7 && chosen <= 7);
                    CHECK(std::abs(out.policy.objective - score(static_cast<int>(chosen))) < 1e-12);
                    for (int q = -7; q <= 7; ++q)
                        if ((q - q0) % step == 0)
                            CHECK(out.policy.objective + 1e-13 >= score(q));
                }
    // With zero terminal/borrow costs and symmetric change costs, recover C01 oracle.
    c = config();
    f = forecast();
    for (int mu = -10; mu <= 10; ++mu) {
        f.mean_change = static_cast<double>(mu) * .017;
        const auto out = cost_decision(a, f, o, {1000}, normal, c);
        const auto old = robust_target(a.position, f, c.target);
        CHECK(out.status == Status::ok && old);
        CHECK(out.policy.target == old.value);
    }
}
void costs() {
    auto o = quote();
    o.ask.value += 2000;
    CostModel m{};
    m.fee_per_asset = {100};
    m.buy_entry_extra = .002;
    m.sell_entry_extra = .003;
    m.buy_exit_extra = .004;
    m.sell_exit_extra = .005;
    m.readjustment = .001;
    m.short_borrow_per_asset_second = .02;
    auto r = resolve_costs(o, {2000000000}, .01, m, Mode::directional);
    CHECK(r.status == Status::ok);
    auto p = project_costs({2}, {-3}, r);
    CHECK(p.status == Status::ok);
    CHECK(std::abs(p.entry - .065) < 1e-15);
    CHECK(std::abs(p.readjustment - .005) < 1e-15);
    CHECK(std::abs(p.exit - .0153) < 1e-15);
    CHECK(std::abs(p.borrow - .12) < 1e-15);
    CHECK(std::abs(p.total - .2053) < 1e-15);
    auto parent = resolve_costs(o, {2000000000}, .01, m, Mode::parent_execution);
    p = project_costs({2}, {-3}, parent);
    CHECK(p.status == Status::ok && p.exit == 0 && std::abs(p.total - .19) < 1e-15);
    // Costs are projections only: no debit, interest or reserve is posted.
    Account a{};
    a.cash = {1000000};
    const auto before = a;
    auto f = forecast();
    auto c = config();
    c.costs = m;
    (void)cost_decision(a, f, quote(), {1000}, normal, c);
    CHECK(a.cash == before.cash && a.financing == before.financing);
    c = config();
    f = forecast();
    f.mean_change = .06;
    f.variance = 0;
    auto cheap = cost_decision(a, f, quote(), {1000}, normal, c);
    c.costs.sell_exit_extra = .1;
    auto costly = cost_decision(a, f, quote(), {1000}, normal, c);
    CHECK(cheap.policy.target.value == 7 && costly.policy.target.value == 0);
    f.mean_change = -.06;
    c = config();
    c.costs.short_borrow_per_asset_second = .1;
    auto borrowed = cost_decision(a, f, quote(), {1000}, normal, c);
    CHECK(borrowed.policy.target.value == 0);
}
void guards() {
    auto o = quote();
    auto f = forecast();
    auto c = config();
    Account a{};
    c.costs.buy_entry_extra = -1;
    CHECK(cost_decision(a, f, o, {1000}, normal, c).status == Status::invalid);
    c = config();
    c.costs.short_borrow_per_asset_second = std::numeric_limits<double>::quiet_NaN();
    CHECK(cost_decision(a, f, o, {1000}, normal, c).status == Status::invalid);
    c = config();
    f.ambiguity = -.01;
    c.costs.sell_exit_extra = 1;
    CHECK(cost_decision(a, f, o, {1000}, normal, c).status == Status::invalid);
    f = forecast();
    c = config();
    c.costs.short_borrow_per_asset_second = 1e308;
    f.horizon = {UINT64_MAX};
    CHECK(cost_decision(a, f, o, {1000}, normal, c).status == Status::overflow);
    f = forecast();
    c = config();
    f.available = {1001};
    CHECK(cost_decision(a, f, o, {1000}, normal, c).status == Status::future);
    f = forecast();
    f.valid_until = {999};
    CHECK(cost_decision(a, f, o, {1000}, normal, c).status == Status::stale);
    f = forecast();
    c = config();
    c.target.limit = {0};
    c.step = {2};
    c.tracking.max_child = {4};
    a.position = {1};
    CHECK(cost_decision(a, f, o, {1000}, normal, c).status == Status::infeasible);
    a = {};
    c = config();
    c.tracking.mode = Mode::parent_execution;
    CHECK(cost_decision(a, f, o, {1000}, normal, c).status == Status::unsupported);
    c = config();
    a.pending_sell = {-1};
    CHECK(cost_decision(a, f, o, {1000}, normal, c).status == Status::invalid);
    ResolvedCosts r{};
    CHECK(project_costs({0}, {1}, r).status == Status::invalid);
}
void commitments() {
    Account a{};
    TrackingConfig tracking{{4}, Mode::directional};
    a.pending_sell = {2};
    auto x = commitment_action({5}, a, {10}, normal, tracking);
    CHECK(x.status == Status::ok && x.delta.value == 0 && x.cancel_sells && !x.cancel_buys);
    a.pending_buy = {6};
    x = commitment_action({5}, a, {10}, normal, tracking);
    CHECK(x.delta.value == 0 && x.cancel_sells && x.cancel_buys);
    a.pending_sell = {0};
    a.pending_buy = {5};
    x = commitment_action({5}, a, {10}, normal, tracking);
    CHECK(x.reason == CommitmentReason::already_covered && x.delta.value == 0 && !x.cancel_buys);
    a.pending_buy = {2};
    x = commitment_action({5}, a, {10}, normal, tracking);
    CHECK(x.delta.value == 3);
    x = commitment_action({0}, a, {10}, normal, tracking);
    CHECK(x.cancel_buys && x.delta.value == 0);
    a = {};
    a.position = {5};
    const Permission reduce{OperationalState::reduce_only, Status::stale, false, true};
    x = commitment_action({-5}, a, {10}, reduce, tracking);
    CHECK(x.delta.value == -4);
    x = commitment_action({10}, a, {10}, reduce, tracking);
    CHECK(x.delta.value == 0);
    a = {};
    x = commitment_action({5}, a, {10}, {}, tracking);
    CHECK(x.status == Status::unavailable && x.delta.value == 0);
    a.position = {3};
    tracking.max_child = {4};
    x = commitment_action({-5}, a, {10}, normal, tracking, {4});
    CHECK(x.delta.value == -4);
    for (int pos = -5; pos <= 5; ++pos)
        for (int buy = 0; buy <= 5; ++buy)
            for (int sell = 0; sell <= 5; ++sell)
                for (int target = -5; target <= 5; ++target) {
                    a = {};
                    a.position = {pos};
                    a.pending_buy = {buy};
                    a.pending_sell = {sell};
                    x = commitment_action({target}, a, {5}, normal, {{4}, Mode::directional});
                    CHECK(x.status == Status::ok);
                    if (x.delta.value > 0) {
                        CHECK(sell == 0);
                        CHECK(admissible_order(a, Side::buy, x.delta, {5}));
                    }
                    if (x.delta.value < 0) {
                        CHECK(buy == 0);
                        CHECK(admissible_order(a, Side::sell, {-x.delta.value}, {5}));
                    }
                    if (x.cancel_buys || x.cancel_sells)
                        CHECK(x.delta.value == 0);
                }
}
void lifecycle() {
    Ledger<> ledger({1, 1, 1}, {1000 * money_scale});
    OrderRequest sell{1, 1, {1, 1, 1}, Side::sell, {2}, {10}};
    CHECK(ledger.submit(sell) == Status::ok);
    CHECK(ledger.accept(1) == Status::ok);
    auto x = commitment_action({5}, ledger.account(), {10}, normal, {{4}, Mode::directional});
    CHECK(x.cancel_sells && x.delta.value == 0);
    CHECK(ledger.request_cancel(1) == Status::ok);
    x = commitment_action({5}, ledger.account(), {10}, normal, {{4}, Mode::directional});
    CHECK(x.delta.value == 0 && ledger.account().pending_sell.value == 2);
    Fill late{1, 1, {1, 1, 1}, {1}, {100 * money_scale}, {10}, {19}, {21}};
    CHECK(ledger.apply(late) == Status::ok);
    CHECK(ledger.account().position.value == -1 && ledger.account().pending_sell.value == 1);
    x = commitment_action({5}, ledger.account(), {10}, normal, {{4}, Mode::directional});
    CHECK(x.delta.value == 0 && x.cancel_sells);
    CHECK(ledger.cancel_ack(1, {20}) == Status::ok);
    CHECK(ledger.account().pending_sell.value == 0);
    x = commitment_action({5}, ledger.account(), {10}, normal, {{4}, Mode::directional});
    CHECK(x.delta.value == 4);
    CHECK(ledger.apply(late) == Status::duplicate);
    CHECK(ledger.account().position.value == -1);
    CHECK(ledger.account().fees.value == 10 && ledger.account().financing.value == 0);
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 2)
            throw std::invalid_argument("group");
        const std::string_view g = argv[1];
        if (g == "oracle")
            oracle();
        else if (g == "costs")
            costs();
        else if (g == "guards")
            guards();
        else if (g == "commitments")
            commitments();
        else if (g == "lifecycle")
            lifecycle();
        else
            throw std::invalid_argument("group");
        std::cout << g << ": " << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
