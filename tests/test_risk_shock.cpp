#include "../scenarios/shock_fixture.hpp"
#include <iostream>
#include <limits>
using namespace research;
using namespace research::qualification;
namespace rs = research::risk_shock;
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
    std::unique_ptr<ScheduleFixture> state;
    std::unique_ptr<liquidation_schedule::Workspace> work{
        std::make_unique<liquidation_schedule::Workspace>()};
    ShockCase c{};
    rs::Calibration cal{};
    explicit Fixture(ShockCase x = {})
        : state(std::make_unique<ScheduleFixture>(x.reference * x.sign, 100)), c(x),
          cal(prepare_shock(*state, c)) {}
    rs::Comparison run() {
        return rs::compare(cal, state->input, state->ledger, {c.execution_volume}, *work);
    }
};
void calibration() {
    CHECK(!rs::calibrate({0}, {1}, {1}));
    CHECK(!rs::calibrate({-1}, {1}, {1}));
    CHECK(!rs::calibrate({max_policy_quantity + 1}, {1}, {1}));
    CHECK(!rs::calibrate({1}, {0}, {1}));
    CHECK(!rs::calibrate({1}, {1}, {0}));
    CHECK(rs::calibrate({2}, {INT64_MAX}, {1}).status == Status::overflow);
    CHECK(rs::calibrate({8}, {1000000}, {100000000}).value.monetary_risk.value == 8000000);
    Fixture f;
    ++f.cal.monetary_risk.value;
    CHECK(f.run().status == Status::invalid);
    --f.cal.monetary_risk.value;
    ++f.state->input.risk.budget.risk_money.value;
    CHECK(f.run().status == Status::invalid);
}
void targets() {
    Fixture f;
    auto r = f.run();
    CHECK(r.status == Status::ok && r.same_guarded_target);
    for (const auto& p : r.candidates)
        CHECK(p.requested.value == 2 && p.guarded_target.value == 2 &&
              p.requested_risk.value == 2000000);
    f.state->input.inputs.sigma_h = {500000};
    r = f.run();
    CHECK(r.candidates[0].requested.value == 2 && r.candidates[1].requested.value == 4);
    CHECK(r.candidates[0].guarded_target.value == 2 && r.candidates[1].guarded_target.value == 4 &&
          !r.same_guarded_target);
    f.state->input.inputs.sigma_h = {8000000};
    r = f.run();
    CHECK(r.candidates[0].requested.value == 2 && r.candidates[1].requested.value == 0 &&
          r.candidates[0].clipped && r.same_guarded_target);
    CHECK(r.candidates[0].guarded_target.value == 0 &&
          r.assessment.breached & risk_budget::volatility);
}
void guard() {
    ShockCase c{};
    c.reference = 8;
    c.announced_volume = c.execution_volume = 10;
    Fixture f(c);
    auto r = f.run();
    CHECK(r.status == Status::ok && r.same_guarded_target);
    CHECK(r.assessment.breached & risk_budget::liquidity);
    CHECK(r.candidates[0].requested.value == 8 && r.candidates[2].requested.value == 1);
    for (const auto& p : r.candidates)
        CHECK(p.guarded_target.value == 1 && std::abs(p.suggested.value) <= 1);
    CHECK(r.announced.duration.value == 103 &&
          r.announced.children == 8);                     // charge until110; fills112..203
    CHECK(f.state->ledger.account().position.value == 8); // targets/projections did not execute
}
void volume() {
    Fixture f;
    auto r = f.run();
    CHECK(r.announced.status == Status::ok && r.execution_scenario.status == Status::ok);
    CHECK(r.announced.duration == r.execution_scenario.duration &&
          r.announced.final_cash == r.execution_scenario.final_cash);
    f.c.execution_volume = 10;
    r = f.run();
    CHECK(r.execution_scenario.duration.value > r.announced.duration.value);
    CHECK(r.execution_scenario.exit_cost == r.announced.exit_cost);
    f.c.execution_volume = 0;
    r = f.run();
    CHECK(r.status == Status::ok && r.announced.cost_defined);
    CHECK(r.execution_scenario.status == Status::infeasible && !r.execution_scenario.cost_defined);
    CHECK(r.execution_scenario.reason == liquidation_schedule::Reason::no_capacity);
    CHECK(r.candidates[0].guarded_target.value == 2); // future execution volume never sizes targets
}
void finance() {
    for (auto sign : {-1, 1}) {
        ShockCase c{};
        c.sign = sign;
        c.gap = 10000000;
        c.half_spread = 100000;
        Fixture f(c);
        auto r = f.run();
        CHECK(r.status == Status::ok);
        CHECK(r.gap_loss.value == 20000000 && r.announced.exit_cost.value == 200200);
        CHECK(r.announced.final_fees.value == 400);
        CHECK(r.before_mark.value - r.announced.final_cash.value ==
              r.gap_loss.value + r.announced.exit_cost.value);
    }
}
void guards() {
    Fixture f;
    f.c.execution_volume = -1;
    CHECK(f.run().status == Status::invalid);
    f.c.execution_volume = 80;
    f.state->input.inputs.sigma_h = {0};
    CHECK(f.run().status == Status::invalid);
    f.state->input.inputs.sigma_h = {1000000};
    f.state->input.status = Status::stale;
    CHECK(f.run().status == Status::stale);
    f.state->input.status = Status::ok;
    f.state->input.now = {2000000000000};
    CHECK(f.run().status == Status::stale);
    Fixture g;
    auto& a = g.state->ledger.account();
    auto pending =
        g.state->ledger.submit({2, 1, {1, 1, 1}, Side::buy, {1}, {100}, 0}, {100000010}, {100});
    CHECK(pending == Status::ok && a.pending_buy.value == 1 && g.run().status == Status::invalid);
}
void immutability() {
    Fixture f;
    const auto before = f.state->ledger.account();
    const auto pace = f.state->input.pacer.view(f.state->input.now);
    for (unsigned i = 0; i < 8; ++i)
        CHECK(f.run().status == Status::ok);
    const auto& after = f.state->ledger.account();
    CHECK(before.cash == after.cash && before.position == after.position &&
          before.fees == after.fees && before.pending_buy == after.pending_buy &&
          before.pending_sell == after.pending_sell);
    const auto afterpace = f.state->input.pacer.view(f.state->input.now);
    CHECK(pace.credit_lo == afterpace.credit_lo && pace.credit_hi == afterpace.credit_hi &&
          pace.rate == afterpace.rate);
}
void matrix() {
    auto work = std::make_unique<liquidation_schedule::Workspace>();
    std::uint64_t n{};
    for_each_shock([&](const ShockCase& c) {
        auto f = std::make_unique<ScheduleFixture>(c.reference * c.sign, 100);
        const auto cal = prepare_shock(*f, c);
        auto r = rs::compare(cal, f->input, f->ledger, {c.execution_volume}, *work);
        CHECK(r.status == Status::ok && r.initial_risk == cal.monetary_risk &&
              r.gap_loss.value == c.reference * c.gap);
        CHECK(r.announced.cost_defined &&
              r.announced.exit_cost.value == c.reference * (c.half_spread + 100));
        CHECK(f->ledger.account().position.value == c.reference * c.sign);
        if (c.execution_volume < 10)
            CHECK(!r.execution_scenario.cost_defined &&
                  r.execution_scenario.status == Status::infeasible);
        else
            CHECK(r.execution_scenario.duration.value >= r.announced.duration.value &&
                  r.execution_scenario.exit_cost == r.announced.exit_cost);
        for (const auto& p : r.candidates)
            CHECK(p.status == Status::ok && p.guarded_target.value >= r.assessment.lower.value &&
                  p.guarded_target.value <= r.assessment.upper.value &&
                  p.guarded_risk.value <= r.initial_risk.value);
        ++n;
    });
    CHECK(n == shock_case_count);
}
} // namespace
int main(int argc, char** argv) {
    try {
        const std::string g = argc == 2 ? argv[1] : "";
        if (g == "calibration")
            calibration();
        else if (g == "targets")
            targets();
        else if (g == "guard")
            guard();
        else if (g == "volume")
            volume();
        else if (g == "finance")
            finance();
        else if (g == "guards")
            guards();
        else if (g == "immutability")
            immutability();
        else if (g == "matrix")
            matrix();
        else
            throw std::runtime_error("group");
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
