#include "../scenarios/domain_fixture.hpp"
#include <algorithm>
#include <cfenv>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
using namespace research;
using namespace research::qualification;
namespace {
unsigned checks{};
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
bool close(double a, double b, double e = 2e-12) {
    return std::abs(a - b) <= e * std::max({1., std::abs(a), std::abs(b)});
}
hd::Point point() {
    return {Status::ok, 0, 1, 1, 1, 2, 0, 4, 0};
}
void domain() {
    auto p = point();
    CHECK(hd::assess({}).status == Status::unavailable);
    for (unsigned i = 0; i < 10; ++i) {
        auto b = p;
        switch (i) {
        case 0:
            b.time = -1;
            break;
        case 1:
            b.horizon = -1;
            break;
        case 2:
            b.inventory = 1e7;
            break;
        case 3:
            b.eta = 0;
            break;
        case 4:
            b.a = -1;
            break;
        case 5:
            b.b = std::numeric_limits<double>::infinity();
            break;
        case 6:
            b.maximum_rate = -1;
            break;
        case 7:
            b.rate_uncertainty = -1;
            break;
        case 8:
            b.time = std::numeric_limits<double>::quiet_NaN();
            break;
        default:
            b.horizon = 1e5;
        }
        CHECK(hd::assess(b).status == Status::invalid);
    }
    p.time = 0;
    p.horizon = std::nextafter(0., 1.);
    CHECK(hd::assess(p).status == Status::overflow);
    CHECK(hd::sell_only_reference({0, 0, 0, 1, 1}).status == Status::invalid);
    CHECK(hd::sell_only_reference({1, 0, 0, -1, 1}).status == Status::invalid);
    CHECK(hd::sell_only_reference({1, 0, 0, 1, 1}, hd::Mandate::projected_zero_terminal).status ==
          Status::invalid);
    CHECK(hd::projected_zero_terminal({1, 1, 0, 1, 1}).status == Status::invalid);
}
void signs() {
    auto p = point();
    auto a = hd::assess(p);
    CHECK(a.direction == hd::Direction::sell && a.rate == 1 && a.sell_only_compatible);
    p.b = -4;
    a = hd::assess(p);
    CHECK(a.direction == hd::Direction::buy && (a.incidents & hd::buying) &&
          !a.sell_only_compatible);
    p.b = -1;
    a = hd::assess(p);
    CHECK(a.rate == .5 && (a.incidents & hd::slower_sale));
    p.b = 2;
    a = hd::assess(p);
    CHECK(a.rate == 2 && (a.incidents & hd::faster_sale));
    p.b = -2;
    a = hd::assess(p);
    CHECK(a.direction == hd::Direction::hold && a.sell_only_compatible);
}
void uncertainty() {
    auto p = point();
    p.rate_uncertainty = 1.1;
    auto a = hd::assess(p);
    CHECK(a.direction == hd::Direction::uncertain && (a.incidents & hd::uncertain_sign) &&
          !a.sell_only_compatible);
    p.rate_uncertainty = .1;
    p.maximum_rate = 1.05;
    a = hd::assess(p);
    CHECK(a.direction == hd::Direction::sell && (a.incidents & hd::rate_capacity) &&
          !a.sell_only_compatible);
}
void capacity() {
    auto p = point();
    p.inventory = 5;
    p.maximum_rate = 4;
    auto a = hd::assess(p);
    CHECK(a.status == Status::ok && !a.completion_possible_under_constant_capacity &&
          a.required_average == 5 && (a.incidents & hd::horizon_capacity));
    p.inventory = 4;
    a = hd::assess(p);
    CHECK(a.completion_possible_under_constant_capacity);
    p.time = 1;
    a = hd::assess(p);
    CHECK((a.incidents & hd::deadline) && (a.incidents & hd::terminal_residual) &&
          !a.sell_only_compatible);
    p.inventory = 0;
    a = hd::assess(p);
    CHECK(a.completion_possible_under_constant_capacity && !(a.incidents & hd::terminal_residual));
    p.time = 0;
    p.b = 1;
    a = hd::assess(p);
    CHECK((a.incidents & hd::sale_from_flat) && !a.sell_only_compatible);
    p.inventory = -1;
    a = hd::assess(p);
    CHECK((a.incidents & hd::short_inventory) && !a.sell_only_compatible);
}
void boundary() {
    unsigned n{};
    for (double eta : {.25, 1., 4.})
        for (double risk : {0., .5, 4.})
            for (double k : {0., .5, 4.})
                for (double t : {.25, 1., 2.})
                    for (double q : {0., 1., 4.}) {
                        informed_hjb::Parameters p{eta, risk, k, 0};
                        const auto b = hd::constant_buy_boundary(p, t, q);
                        CHECK(b.status == Status::ok && b.defined && b.within_drift_domain &&
                              b.rate_sensitivity > 0);
                        p.drift = b.critical_drift;
                        const auto c = informed_hjb::evaluate(p, t, q);
                        CHECK(c.status == Status::ok &&
                              std::abs(c.unconstrained_sell_rate) < 1e-11);
                        p.drift = b.critical_drift + 1;
                        CHECK(informed_hjb::evaluate(p, t, q).unconstrained_sell_rate < 0);
                        p.drift = b.critical_drift - 1;
                        CHECK(informed_hjb::evaluate(p, t, q).unconstrained_sell_rate > 0);
                        ++n;
                    }
    CHECK(n == 243);
    CHECK(!hd::constant_buy_boundary({1, 0, 1, 0}, 0, 1).defined);
}
void terminal() {
    const hd::Scenario s{1, 4, 0, 1, 1};
    const auto soft = hd::sell_only_reference(s),
               hard = hd::sell_only_reference(s, hd::Mandate::hard_completion);
    CHECK(soft.status == Status::ok && hard.status == Status::ok);
    CHECK(close(soft.remaining, 1. / 3) && !soft.completed && hard.completed);
    CHECK(close(soft.initial_rate, 2. / 3) && hard.initial_rate == 1);
    CHECK(hd::sample(soft, 1).rate == 0 && hd::sample(soft, 1).at_terminal);
    CHECK(hd::sample(soft, 1.1).status == Status::stale);
    CHECK(hd::sample(soft, -.1).status == Status::invalid);
    CHECK(hd::sell_only_reference({1, 4, 0, 1, 0}, hd::Mandate::hard_completion).status ==
          Status::infeasible);
    CHECK(hd::sell_only_reference({1, 4, 0, 1, 0}).objective == 2);
}
void waiting() {
    const auto soft = hd::sell_only_reference({1, 4, 16, 1, 1});
    CHECK(soft.status == Status::ok && soft.start > 0 && soft.remaining > 0 &&
          soft.initial_rate == 0);
    CHECK(hd::sample(soft, soft.start / 2).inventory == 1);
    CHECK(close(2 * soft.scenario.eta * (soft.initial_rate + soft.acceleration * soft.duration),
                soft.scenario.terminal * soft.remaining));
    const auto hard = hd::sell_only_reference({1, 0, 16, 1, 1}, hd::Mandate::hard_completion);
    CHECK(hard.status == Status::ok && hard.start == .5 && hard.duration == .5 && hard.completed &&
          hard.initial_rate == 0);
    const auto hold = hd::sell_only_reference({1, 0, 16, 1, 1});
    CHECK(hold.remaining == 1 && hold.duration == 0 && hold.objective == -16);
}
void early() {
    const auto p = hd::sell_only_reference({1, 4, -16, 1, 1});
    CHECK(p.status == Status::ok && p.completed && p.start == 0 && p.end == .5 &&
          p.initial_rate == 4);
    CHECK(close(p.initial_rate + p.acceleration * p.duration, 0));
    CHECK(hd::sample(p, .75).inventory == 0 && hd::sample(p, .75).rate == 0);
    CHECK(close(p.objective, 16. / 3));
    for (double mu : {-4., 4.}) {
        const auto h = hd::sell_only_reference({1, 0, mu, 1, 1}, hd::Mandate::hard_completion);
        CHECK(h.status == Status::ok && h.duration == 1 && h.completed);
    }
}
void projection() {
    const hd::Scenario s{1, 0, -16, 1, 1};
    const auto o = hd::sell_only_reference(s), p = hd::projected_zero_terminal(s);
    CHECK(o.status == Status::ok && p.status == Status::ok && o.completed && p.completed);
    CHECK(o.optimal_for_declared_problem && !p.optimal_for_declared_problem);
    CHECK(p.objective > o.objective + 3 && p.end < o.end && p.peak_rate > o.peak_rate);
    for (double mu : {-1., 0., 1.}) {
        const hd::Scenario c{1, 0, mu, 4, 1};
        const auto a = hd::sell_only_reference(c), b = hd::projected_zero_terminal(c);
        CHECK(close(a.objective, b.objective) && close(a.remaining, b.remaining));
    }
}
void matrix() {
    unsigned n{}, valid{};
    for_each_domain_policy([&](unsigned id, const hd::Policy& p) {
        n = id;
        if (p.status != Status::ok) {
            CHECK(p.mandate == hd::Mandate::hard_completion && p.scenario.horizon == 0 &&
                  p.scenario.inventory > 0 && p.status == Status::infeasible);
            return;
        }
        ++valid;
        CHECK(close(p.mass_residual, 0) &&
              close(p.objective, p.impact + p.drift_cost + p.terminal_cost));
        double previous = p.scenario.inventory;
        for (unsigned j = 0; j <= 128; ++j) {
            const auto v = hd::sample(p, p.scenario.horizon * static_cast<double>(j) / 128);
            CHECK(v.status == Status::ok && v.inventory >= 0 && v.rate >= 0 &&
                  v.inventory <= previous + 1e-12);
            previous = v.inventory;
        }
        domain_queries(p, [&](double t) { CHECK(hd::sample(p, t).status == Status::ok); });
        if (p.mandate == hd::Mandate::hard_completion)
            CHECK(p.completed);
        if (p.duration > 0 && p.mandate != hd::Mandate::projected_zero_terminal)
            CHECK(close(2 * p.scenario.eta * p.acceleration, p.scenario.drift));
    });
    CHECK(n == 1262 && valid == 1172);
    std::cout << "policies=" << n << " valid=" << valid << '\n';
}
void quadrature() {
    for (const hd::Scenario s : {hd::Scenario{1, 4, -16, 1, 1}, hd::Scenario{1, 4, 16, 1, 1},
                                 hd::Scenario{.25, .5, -1, 4, 2}}) {
        const auto p = hd::sell_only_reference(s);
        CHECK(p.status == Status::ok);
        constexpr unsigned steps = 20000;
        double cost{};
        const double dt = s.horizon / steps;
        for (unsigned i = 0; i < steps; ++i) {
            const auto v = hd::sample(p, (static_cast<double>(i) + .5) * dt);
            CHECK(v.status == Status::ok);
            cost += v.running_cost * dt;
        }
        CHECK(close(cost + p.terminal_cost, p.objective, 1e-8));
    }
}
void rounding() {
    const auto policy = hd::sell_only_reference({1, 0, 0, 1, 1});
    const int old = std::fegetround();
    (void)std::fesetround(FE_UPWARD);
    const auto a = hd::assess(point());
    const auto b = hd::sell_only_reference({1, 0, 0, 1, 1});
    const auto c = hd::sample(policy, .5);
    (void)std::fesetround(old);
    CHECK(a.status == Status::invalid && b.status == Status::invalid &&
          c.status == Status::invalid);
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 2)
            throw std::runtime_error("group");
        const std::string_view g = argv[1];
        if (g == "domain")
            domain();
        else if (g == "signs")
            signs();
        else if (g == "uncertainty")
            uncertainty();
        else if (g == "capacity")
            capacity();
        else if (g == "boundary")
            boundary();
        else if (g == "terminal")
            terminal();
        else if (g == "waiting")
            waiting();
        else if (g == "early")
            early();
        else if (g == "projection")
            projection();
        else if (g == "matrix")
            matrix();
        else if (g == "quadrature")
            quadrature();
        else if (g == "rounding")
            rounding();
        else
            throw std::runtime_error("group");
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
