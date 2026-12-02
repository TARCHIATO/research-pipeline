#include "research/simulation.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace {
using namespace research;
unsigned checks = 0;
void check(bool value, const char* expr, int line) {
    ++checks;
    if (!value)
        throw std::runtime_error(std::string(expr) + " at line " + std::to_string(line));
}
#define CHECK(...) check(static_cast<bool>((__VA_ARGS__)), #__VA_ARGS__, __LINE__)
const Identity identity{1, 1, 1};
Observation observation(std::uint64_t n = 1, std::uint64_t now = 100) {
    return {{{1, 1, 1}, n, {now}, {now}, Quality::valid, n == 1},
            {99'990'000},
            {100'010'000},
            {100},
            {100}};
}
OrderRequest order(std::uint64_t id = 1, Side side = Side::buy, std::int64_t q = 10) {
    return {id, 1, identity, side, {q}, {10}};
}
Fill fill(std::uint64_t id = 1, std::uint64_t oid = 1, std::int64_t q = 4,
          std::int64_t p = 100'000'000) {
    return {id, oid, identity, {q}, {p}, {1000}, {20}, {30}};
}
void units() {
    CHECK(from_ticks({12}, {10'000}).value.value == 120'000);
    CHECK(to_ticks_exact({120'000}, {10'000}).value.value == 12);
    CHECK(!to_ticks_exact({120'001}, {10'000}));
    CHECK(!from_ticks({-1}, {10'000}));
    CHECK(from_ticks({std::numeric_limits<std::int64_t>::max()}, {2}).status == Status::overflow);
    CHECK(from_lots({3}, {100}).value.value == 300);
    CHECK(to_lots_exact({300}, {100}).value.value == 3);
    CHECK(!to_lots_exact({301}, {100}));
    CHECK(!from_lots({1}, {0}));
    CHECK(from_currency(100.123456).value.value == 100'123'456);
    CHECK(!from_currency(std::numeric_limits<double>::infinity()));
    CHECK(!from_currency(std::numeric_limits<double>::quiet_NaN()));
    CHECK(!from_currency(-1));
    CHECK(from_currency(1e100).status == Status::overflow);
    const auto rho = density_per_price(20, .01);
    CHECK(rho && std::abs(rho.value * .01 - 20) < 1e-12);
    CHECK(!density_per_price(1, 0));
    CHECK(absolute_sigma_per_sqrt_second(100, .2, 100).value == 2);
    CHECK(!absolute_sigma_per_sqrt_second(100, .2, 0));
    CHECK(notional({std::numeric_limits<std::int64_t>::max()}, {2}).status == Status::overflow);
    CHECK(advance({std::numeric_limits<std::uint64_t>::max()}, {1}).status == Status::overflow);
    CHECK(std::abs(seconds({123'000'000}) - .123) < 1e-15);
}
void ledger() {
    Ledger<8, 16> l(identity, {1000 * money_scale});
    CHECK(l.submit(order()) == Status::ok);
    CHECK(l.account().position.value == 0 && l.account().cash.value == 1000 * money_scale);
    CHECK(l.account().pending_buy.value == 10);
    CHECK(l.apply(fill()) == Status::ok); // fill can race acceptance
    CHECK(l.account().position.value == 4 && l.account().cash.value == 599'999'000);
    CHECK(l.account().pending_buy.value == 6 && l.account().fees.value == 1000);
    CHECK(l.apply(fill()) == Status::duplicate);
    CHECK(l.account().fill_count == 1);
    auto conflict = fill();
    conflict.price.value += 1;
    CHECK(l.apply(conflict) == Status::conflict);
    auto extra = fill(2, 1, 7);
    CHECK(l.apply(extra) == Status::overfill);
    CHECK(l.account().cash.value == 599'999'000 && l.account().fill_count == 1);
    CHECK(l.apply(fill(2, 1, 6, 101'000'000)) == Status::ok);
    CHECK(l.order(1)->state == OrderState::filled && l.account().pending_buy.value == 0);
    CHECK(l.account().cash.value == -6'002'000 && l.account().position.value == 10);
    CHECK(l.submit(order(2, Side::sell, 10)) == Status::ok);
    CHECK(l.apply(fill(3, 2, 10, 102'000'000)) == Status::ok);
    CHECK(l.account().position.value == 0 && l.account().cash.value == 1'013'997'000);
    CHECK(l.liquidation_value({99'000'000}, {101'000'000}).value == l.account().cash);
    CHECK(!l.liquidation_value({101'000'000}, {99'000'000}));
    Ledger<4, 4> shorted(identity, {1000 * money_scale});
    CHECK(shorted.submit(order(1, Side::sell, 2)) == Status::ok);
    CHECK(shorted.apply(fill(1, 1, 2)) == Status::ok);
    CHECK(shorted.liquidation_value({99'000'000}, {101'000'000}).value.value == 997'999'000);
    Ledger<4, 1> bounded(identity, {1000 * money_scale});
    CHECK(bounded.submit(order()) == Status::ok);
    CHECK(bounded.apply(fill()) == Status::ok);
    const auto before = bounded.account();
    CHECK(bounded.apply(fill(2)) == Status::capacity);
    CHECK(bounded.account().cash == before.cash && bounded.account().position == before.position);
    Ledger<4, 4> overflow(identity, {std::numeric_limits<std::int64_t>::max()});
    CHECK(overflow.submit(order(1, Side::sell, 10)) == Status::ok);
    CHECK(overflow.apply(fill()) == Status::overflow);
    CHECK(overflow.account().fill_count == 0 && overflow.account().position.value == 0);
    auto neg = fill();
    neg.quantity.value = -1;
    CHECK(l.apply(neg) == Status::invalid);
    auto wrong = fill(99);
    wrong.identity.generation = 2;
    CHECK(l.apply(wrong) == Status::invalid);
}
void lifecycle() {
    Ledger<4, 8> l(identity, {1000 * money_scale});
    CHECK(l.submit(order()) == Status::ok);
    CHECK(l.submit(order()) == Status::duplicate);
    CHECK(l.submit(order(1, Side::buy, 11)) == Status::conflict);
    CHECK(l.request_cancel(1) == Status::ok);
    CHECK(l.accept(1) == Status::ok);
    CHECK(l.account().pending_buy.value == 10); // cancel request does not release risk
    CHECK(l.apply(fill()) == Status::ok);
    CHECK(l.cancel_ack(1, {19}) == Status::wrong_state);
    CHECK(l.cancel_ack(1, {25}) == Status::ok);
    CHECK(l.account().pending_buy.value == 0);
    auto late = fill(2, 1, 2);
    late.available = {100};
    late.exchange = {24};
    CHECK(l.apply(late) == Status::ok);
    CHECK(l.account().position.value == 6 && l.account().pending_buy.value == 0);
    auto impossible = fill(3, 1, 2);
    impossible.exchange = {26};
    CHECK(l.apply(impossible) == Status::wrong_state);
    CHECK(l.cancel_ack(1, {25}) == Status::duplicate);
    CHECK(l.cancel_ack(1, {26}) == Status::conflict);
    CHECK(l.accept(99) == Status::unknown_order);
    CHECK(l.submit(order(2)) == Status::ok);
    CHECK(l.reject(2) == Status::ok);
    CHECK(l.apply(fill(3, 2)) == Status::wrong_state);
    CHECK(l.account().pending_buy.value == 0);
    // In-process checkpoint/restart: exact retained identities prevent double fill.
    auto restored = l;
    CHECK(restored.apply(late) == Status::duplicate);
    auto another = fill(4, 1, 1);
    another.exchange = {23};
    another.available = {110};
    CHECK(l.apply(another) == Status::ok && restored.apply(another) == Status::ok);
    CHECK(l.account().cash == restored.account().cash &&
          l.account().position == restored.account().position);
    CHECK(l.submit(order(3)) == Status::ok);
    CHECK(l.submit(order(4)) == Status::ok);
    CHECK(l.submit(order(5)) == Status::capacity);
}
void supervision() {
    Supervisor s({{10}, {20}});
    CHECK(!s.check({0}).may_increase);
    auto o = observation();
    CHECK(s.observe(o, {100}) == Status::ok);
    CHECK(s.check({110}).may_increase);
    CHECK(s.check({111}).state == OperationalState::degraded);
    CHECK(!s.check({121}).may_increase); // silence, no next tick required
    CHECK(!s.check({121}).may_reduce);   // no executable fresh quote
    o = observation(2, 122);
    o.stamp.quality = Quality::invalid;
    CHECK(s.observe(o, {122}) == Status::invalid);
    CHECK(!s.check({122}).may_increase);
    o = observation(3, 123);
    CHECK(s.observe(o, {123}) == Status::incompatible);
    o.stamp.full_snapshot = true;
    CHECK(s.observe(o, {123}) == Status::ok);
    o = observation(5, 124);
    CHECK(s.observe(o, {124}) == Status::gap);
    CHECK(!s.check({124}).may_increase);
    o.stamp.full_snapshot = true;
    CHECK(s.observe(o, {124}) == Status::ok);
    auto future = observation(6, 200);
    CHECK(s.observe(future, {125}) == Status::future);
    CHECK(!s.check({125}).may_increase);
    CHECK(s.check({120}).reason == Status::invalid);
    auto rollback = observation(7, 121);
    rollback.stamp.full_snapshot = true;
    CHECK(s.observe(rollback, {121}) == Status::invalid);
    auto f = forecast_imbalance(observation(), {100}, {});
    CHECK(f);
    CHECK(validate_forecast(f.value, observation(), {100}) == Status::ok);
    CHECK(validate_forecast(f.value, observation(), {99}) == Status::future);
    CHECK(validate_forecast(f.value, observation(), {f.value.valid_until.value + 1}) ==
          Status::stale);
    f.value.basis.identity.generation = 3;
    CHECK(validate_forecast(f.value, observation(), {100}) == Status::incompatible);
    Supervisor identities({{10}, {20}});
    CHECK(identities.observe(observation(), {100}) == Status::ok);
    auto changed = observation(1, 101);
    changed.stamp.identity.generation = 2;
    CHECK(identities.observe(changed, {101}) == Status::incompatible);
    identities.authorize_identity(changed.stamp.identity);
    CHECK(identities.observe(changed, {101}) == Status::ok);
    auto conflicting = changed;
    conflicting.ask.value++;
    CHECK(identities.observe(conflicting, {101}) == Status::conflict);
    CHECK(!identities.check({101}).may_increase);
}
void decision() {
    Forecast f{};
    f.mean_change = .1;
    f.variance = .04;
    f.ambiguity = .01;
    TargetConfig c{.02, .5, {50}};
    CHECK(robust_target({0}, f, c).value.value == 3 || robust_target({0}, f, c).value.value == 4);
    f.mean_change = .02;
    CHECK(robust_target({0}, f, c).value.value == 0);
    f.mean_change = std::numeric_limits<double>::quiet_NaN();
    CHECK(!robust_target({0}, f, c));
    // Exhaustive integer oracle, independently enumerating ALL feasible targets.
    for (int mu = -10; mu <= 10; ++mu)
        for (int q0 = -8; q0 <= 8; ++q0)
            for (int zero = 0; zero <= 1; ++zero) {
                f.mean_change = static_cast<double>(mu) * .013;
                f.variance = zero == 1 ? 0 : .03;
                c.limit = {7};
                const auto chosen = robust_target({q0}, f, c);
                CHECK(chosen);
                const double score = target_objective(chosen.value, {q0}, f, c);
                for (int q = -7; q <= 7; ++q)
                    CHECK(score + 1e-14 >= target_objective({q}, {q0}, f, c));
                // Currency rescaling transforms gamma inversely and preserves q.
                auto fc = f;
                fc.mean_change *= 100;
                fc.variance *= 10'000;
                fc.ambiguity *= 100;
                auto cc = c;
                cc.cost_per_asset *= 100;
                cc.risk_aversion /= 100;
                const auto rescaled = robust_target({q0}, fc, cc);
                CHECK(rescaled);
                CHECK(std::abs(target_objective(rescaled.value, {q0}, f, c) - score) < 1e-12);
            }
    f.mean_change = .1;
    f.variance = 1e308;
    c.risk_aversion = 1e308;
    CHECK(robust_target({0}, f, c).status == Status::overflow);
}
void risk() {
    const auto o = observation();
    RiskConfig c{{50}, {1000 * money_scale}, .2};
    CHECK(position_limit(o, c).value.value == 9);
    c.max_notional = {100'000 * money_scale};
    CHECK(position_limit(o, c).value.value == 20);
    Account a{};
    a.position = {10};
    a.pending_buy = {5};
    a.pending_sell = {7};
    CHECK(!admissible_order(a, Side::buy, {6}, {20}));
    CHECK(admissible_order(a, Side::buy, {5}, {20}));
    CHECK(admissible_order(a, Side::sell, {3}, {20}, true));
    CHECK(!admissible_order(a, Side::sell, {4}, {20}, true));
    a.position = {-10};
    a.pending_buy = {5};
    a.pending_sell = {0};
    CHECK(admissible_order(a, Side::buy, {5}, {20}, true));
    CHECK(!admissible_order(a, Side::buy, {6}, {20}, true));
    a = {};
    a.pending_buy = {20};
    a.pending_sell = {20};
    CHECK(!admissible_order(a, Side::buy, {1}, {20})); // opposite orders are not netted
    CHECK(!admissible_order(a, Side::sell, {1}, {20}));
    a = {};
    a.position = {30};
    CHECK(admissible_order(a, Side::sell, {10}, {20}));
    CHECK(!admissible_order(a, Side::buy, {1}, {20}));
    a.position = {std::numeric_limits<std::int64_t>::min()};
    CHECK(!admissible_order(a, Side::buy, {1}, {20}, true));
    CHECK(!tracking_delta({0}, a, {20},
                          Permission{OperationalState::normal, Status::ok, true, true}, {}));
    DrawdownBudget dd{{1000}, {100}, false};
    CHECK(dd.update({950}) == Status::ok && !dd.breached);
    CHECK(dd.update({900}) == Status::ok && dd.breached);
    CHECK(dd.update({1100}) == Status::ok && dd.breached); // recovery needs an explicit policy
}
void control() {
    Account a{};
    const Permission normal{OperationalState::normal, Status::ok, true, true};
    const Permission reduce{OperationalState::reduce_only, Status::stale, false, true};
    CHECK(tracking_delta({20}, a, {50}, normal, {{10}, Mode::directional}).value.value == 10);
    a.pending_buy = {8};
    CHECK(tracking_delta({20}, a, {50}, normal, {{10}, Mode::directional}).value.value == 10);
    a.pending_buy = {18};
    CHECK(tracking_delta({20}, a, {50}, normal, {{10}, Mode::directional}).value.value == 2);
    a = {};
    a.position = {10};
    CHECK(tracking_delta({-10}, a, {50}, reduce, {{30}, Mode::directional}).value.value == -10);
    CHECK(!tracking_delta({0}, a, {50}, {}, {}));
    CHECK(!tracking_delta({20}, a, {10}, normal, {}));
    const ParentOrder parent{Side::sell, {10}, {1000}};
    CHECK(parent_delta(parent, a, {50}, normal, {4}, {100}).value.value == -4);
    CHECK(parent_delta(parent, a, {50}, normal, {4}, {1000}).status == Status::infeasible);
    CHECK(!tracking_delta({0}, a, {50}, normal, {{10}, Mode::parent_execution}));
}
void replay() {
    SimulationConfig sc{};
    SyntheticMarket market(sc);
    std::vector<Observation> stream;
    for (int i = 0; i < 1200; ++i) {
        auto o = market.next();
        CHECK(o);
        stream.push_back(o.value);
    }
    PipelineConfig config{};
    config.forecast.imbalance_coefficient = .05;
    auto a = std::make_unique<Pipeline>(config), b = std::make_unique<Pipeline>(config);
    std::unordered_map<std::uint64_t, OrderRequest> submitted;
    std::int64_t cash = config.initial_cash.value, position = 0, fees = 0;
    std::uint64_t fill_count = 0;
    for (std::size_t i = 0; i < stream.size(); ++i) {
        const auto x = a->on_observation(stream[i]), y = b->on_observation(stream[i]);
        CHECK(x.digest == y.digest);
        CHECK(a->terminal_fault() == Status::ok);
        if (x.submitted.id != 0)
            submitted.emplace(x.submitted.id, x.submitted);
        if (x.fill.id != 0) {
            const auto& request = submitted.at(x.fill.order_id);
            CHECK(x.fill.exchange.value >= request.sent.value + config.order_latency.value);
            CHECK(x.fill.price == (request.side == Side::buy ? stream[i].ask : stream[i].bid));
            // Independent manual reference arithmetic, bounded in this scenario.
            const auto signed_q =
                request.side == Side::buy ? x.fill.quantity.value : -x.fill.quantity.value;
            cash -= signed_q * x.fill.price.value + x.fill.fees.value;
            position += signed_q;
            fees += x.fill.fees.value;
            ++fill_count;
        }
        CHECK(x.account.cash.value == cash && x.account.position.value == position &&
              x.account.fees.value == fees && x.account.fill_count == fill_count);
        CHECK(std::abs(position) <= config.risk.max_position.value);
    }
    CHECK(fill_count > 100);
    // Generate two complete streams, perturb only their suffix, then compare all
    // prefix decisions and ledger digests. No evaluator is visible to Pipeline.
    auto altered = stream;
    for (std::size_t i = 600; i < altered.size(); ++i) {
        altered[i].bid.value += 1'000'000;
        altered[i].ask.value += 1'000'000;
        altered[i].bid_size.value = 1;
    }
    auto c = std::make_unique<Pipeline>(config), d = std::make_unique<Pipeline>(config);
    bool diverged = false;
    for (std::size_t i = 0; i < stream.size(); ++i) {
        const auto x = c->on_observation(stream[i]), y = d->on_observation(altered[i]);
        if (i < 600)
            CHECK(x.digest == y.digest && x.decision.target == y.decision.target);
        else if (x.digest != y.digest)
            diverged = true;
    }
    CHECK(diverged);
    CHECK(!c->on_timer(
                {stream.back().stamp.available.value + config.supervision.expire_after.value + 1})
               .may_increase);
    // Replay rejects a generation jump instead of silently using old features.
    auto fault = stream.back();
    fault.stamp.sequence++;
    fault.stamp.available.value++;
    fault.stamp.identity.generation = 2;
    CHECK(c->on_observation(fault).status == Status::incompatible);
    CHECK(!c->on_timer(fault.stamp.available).may_increase);
    // IOC consumes no more than the displayed side; the residual is canceled.
    auto partial = std::make_unique<Pipeline>(config);
    auto first = observation(1, 100'000'000);
    first.bid_size = {1000};
    first.ask_size = {100};
    const auto submitted_step = partial->on_observation(first);
    CHECK(submitted_step.submitted.id != 0 && submitted_step.submitted.side == Side::buy);
    auto second = observation(2, 200'000'000);
    second.ask_size = {1};
    const auto partial_step = partial->on_observation(second);
    CHECK(partial_step.fill.quantity.value == 1 &&
          partial_step.canceled_order_id == submitted_step.submitted.id);
    CHECK(partial_step.account.position.value == 1);
    auto loss_config = config;
    loss_config.drawdown_limit = {1};
    auto budgeted = std::make_unique<Pipeline>(loss_config);
    SyntheticMarket loss_market({7, Scenario::no_alpha, {100'000'000}});
    bool latched = false;
    for (unsigned i = 0; i < 100; ++i) {
        const auto o = loss_market.next();
        CHECK(o);
        const auto step = budgeted->on_observation(o.value);
        if (step.permission.state == OperationalState::reduce_only)
            latched = true;
        if (latched && step.submitted.id != 0) {
            CHECK(step.submitted.quantity.value <= std::abs(step.account.position.value));
            CHECK((step.account.position.value > 0 && step.submitted.side == Side::sell) ||
                  (step.account.position.value < 0 && step.submitted.side == Side::buy));
        }
    }
    CHECK(latched && budgeted->account().position.value == 0);
    auto wide_pipeline = std::make_unique<Pipeline>(config);
    auto wide = observation();
    wide.bid = {99 * money_scale};
    wide.ask = {101 * money_scale};
    wide.bid_size = {1000};
    wide.ask_size = {100};
    const auto wide_step = wide_pipeline->on_observation(wide);
    CHECK(wide_step.cost_per_asset >= 1.001 && wide_step.submitted.id == 0 &&
          wide_step.decision.target.value == 0);
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 2)
            throw std::invalid_argument("Expected test group");
        const std::string_view group = argv[1];
        if (group == "units")
            units();
        else if (group == "ledger")
            ledger();
        else if (group == "lifecycle")
            lifecycle();
        else if (group == "supervision")
            supervision();
        else if (group == "decision")
            decision();
        else if (group == "risk")
            risk();
        else if (group == "control")
            control();
        else if (group == "replay")
            replay();
        else
            throw std::invalid_argument("Unknown group");
        std::cout << group << ": " << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
