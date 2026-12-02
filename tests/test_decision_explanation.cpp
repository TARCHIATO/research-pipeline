#include "research/decision_explanation.hpp"
#include <cmath>
#include <iostream>
#include <limits>
using namespace research;
namespace dx = decision_explanation;
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
native_actor::IntentSnapshot make(double mean = .012, double ambiguity = .001,
                                  double variance = .002, double gamma = .1,
                                  std::int64_t current = 0) {
    native_actor::IntentSnapshot s{};
    s.valid = s.forecast_known = true;
    s.at = {1000};
    s.observation = {{{1, 1, 1}, 1, {1000}, {1000}, Quality::valid, true},
                     {99990000},
                     {100010000},
                     {1000},
                     {1000}};
    s.forecast = {s.observation.stamp, {1000}, {1100}, {1000000000}, mean, variance, ambiguity, 1};
    s.risk_status = s.forecast_status = s.native_status = Status::ok;
    s.permission = {OperationalState::normal, Status::ok, true, true};
    s.account.position = {current};
    CostPolicyConfig c{};
    c.target = {.005, gamma, {4}};
    c.risk = {{4}, {100000 * money_scale}, 1};
    c.tracking.max_child = {4};
    c.costs.fee_per_asset = {1000};
    s.cost = cost_decision(s.account, s.forecast, s.observation, s.at, s.permission, c);
    s.policy = s.cost.policy;
    s.suggested = {s.policy.target.value - current};
    s.native_remaining = s.suggested;
    return s;
}
int main(int argc, char** argv) {
    try {
        CHECK(argc == 2);
        const std::string group = argv[1];
        auto s = make();
        if (group == "cost") {
            auto e = dx::explain(s, .1);
            CHECK(e.status == Status::ok && e.consistent && e.economic_hold && e.costs_block &&
                  !e.risk_blocks && !e.ambiguity_blocks && !e.execution_blocked);
            CHECK(std::abs(e.long_threshold - .0231) < 1e-14 && e.plus_one < 0 &&
                  e.best_without_costs.value > 0);
            CHECK(s.cost.policy.reason == TargetReason::ambiguity_band);
        } else if (group == "risk") {
            s = make(.025, .001, .08);
            const auto e = dx::explain(s, .1);
            CHECK(e.consistent && e.economic_hold && e.risk_blocks && e.costs_block);
        } else if (group == "ambiguity") {
            s = make(.03, .02);
            const auto e = dx::explain(s, .1);
            CHECK(e.consistent && e.economic_hold && e.ambiguity_blocks);
        } else if (group == "trade" || group == "permission" || group == "pending") {
            s = make(.1);
            if (group == "permission")
                s.permission.may_increase = s.permission.may_reduce = false;
            if (group == "pending")
                s.venue_pending = true;
            const auto e = dx::explain(s, .1);
            CHECK(e.consistent && !e.economic_hold && e.best.value == 4 &&
                  e.execution_blocked == (group == "permission") &&
                  e.waiting_pending == (group == "pending") && !e.already_reached);
        } else if (group == "reached") {
            s = make(.1);
            s.account.position = {4};
            s.suggested = {0};
            s.native_remaining = {0};
            const auto e = dx::explain(s, .1);
            CHECK(e.consistent && e.already_reached && !e.execution_blocked && !e.waiting_pending);
        } else if (group == "nonflat") {
            s = make(-.06, .001, .002, .1, 2);
            s.account.position = {3};
            const auto e = dx::explain(s, .1);
            CHECK(e.consistent && !e.flat_thresholds && e.best.value < 0);
        } else if (group == "tie") {
            s = make(0, 0, 0, 0);
            const auto e = dx::explain(s, 0);
            CHECK(e.consistent && e.best.value == 0 && e.best_without_costs.value == 0);
        } else if (group == "unavailable") {
            s.forecast_known = false;
            CHECK(dx::explain(s, .1).status == Status::unavailable);
        } else if (group == "future") {
            s.forecast.available = {1001};
            CHECK(dx::explain(s, .1).status == Status::invalid);
        } else if (group == "grid") {
            s.policy.step = {0};
            CHECK(dx::explain(s, .1).status == Status::invalid);
        } else if (group == "numeric") {
            s.forecast.mean_change = std::numeric_limits<double>::quiet_NaN();
            CHECK(dx::explain(s, .1).status == Status::invalid);
        } else if (group == "mismatch") {
            s.policy.candidate = {1};
            CHECK(!dx::explain(s, .1).consistent);
        } else if (group == "asymmetric") {
            ResolvedCosts c{Status::ok, Mode::directional, {1000000000}, .01, .02, .03, .04, .05,
                            .06};
            Forecast f{};
            f.mean_change = .5;
            f.ambiguity = .01;
            f.variance = .2;
            auto e = dx::decompose({-2}, {1}, f, .1, c);
            CHECK(std::abs(e.gain + 1) < 1e-14 && std::abs(e.entry - .06) < 1e-14 &&
                  std::abs(e.readjustment - .09) < 1e-14 && std::abs(e.exit - .10) < 1e-14 &&
                  std::abs(e.borrow - .12) < 1e-14 && std::abs(e.risk - .04) < 1e-14 &&
                  std::abs(e.objective + 1.43) < 1e-14);
        } else
            throw std::runtime_error("unknown group");
        std::cout << group << " passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
