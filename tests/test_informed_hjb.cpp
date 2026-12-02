#include "../scenarios/hjb_fixture.hpp"
#include "kinetic_hjb/riccati.hpp"
#include <iostream>
#include <limits>
#include <stdexcept>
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
void domain() {
    CHECK(hj::validate({1, 0, 0, 0}, 0) == Status::ok);
    for (double bad : {-1.0, std::numeric_limits<double>::infinity(),
                       std::numeric_limits<double>::quiet_NaN()}) {
        CHECK(hj::solve({bad, 1, 1, 0}, 1).status == Status::invalid);
        CHECK(hj::solve({1, bad, 1, 0}, 1).status == Status::invalid);
        CHECK(hj::solve({1, 1, bad, 0}, 1).status == Status::invalid);
        CHECK(hj::solve({1, 1, 1, 0}, bad).status == Status::invalid);
    }
    CHECK(hj::solve({0, 0, 0, 0}, 1).status == Status::invalid);
    CHECK(hj::solve({1, 1, 1, 1e13}, 1).status == Status::invalid);
    CHECK(hj::solve({1, 1, 1, 0}, 1e7).status == Status::invalid);
    CHECK(hj::evaluate({1, 1, 1, 0}, 1, 1e10).status == Status::invalid);
    CHECK(hj::evaluate({1, 1, 1, 0}, 1, std::numeric_limits<double>::quiet_NaN()).status ==
          Status::invalid);
}
void terminal() {
    for (double q : {-2.0, 0.0, 2.0}) {
        const auto v = hj::evaluate({.1, 2, 3, .7}, 0, q);
        CHECK(v.status == Status::ok && v.at_terminal && !v.sell_only_instantaneous);
        CHECK(v.coefficients.a == 3 && v.coefficients.b == 0 && v.coefficients.c == 0);
        CHECK(hjb_near(v.value, 1.5 * q * q) && hjb_near(v.inventory_gradient, 3 * q));
    }
}
void zero() {
    for (double t : {0.0, .1, 1.0, 10.0}) {
        const auto c = hj::solve({.2, 0, .3, 0}, t);
        CHECK(c.status == Status::ok && c.b == 0 && c.c == 0);
        CHECK(hjb_near(c.a, .3 / (1 + .3 * t / .4)));
        const auto free = hj::solve({.2, 0, 0, .7}, t);
        CHECK(free.a == 0 && hjb_near(free.b, -.7 * t));
        CHECK(hjb_near(free.c, -.7 * .7 * t * t * t / (12 * .2)));
    }
}
void drift() {
    for (double q : {-2.0, 0.0, 2.0}) {
        const auto positive = hj::evaluate({.2, .3, .4, .7}, 1, q),
                   negative = hj::evaluate({.2, .3, .4, -.7}, 1, q),
                   null = hj::evaluate({.2, .3, .4, 0}, 1, q);
        CHECK(positive.coefficients.a == negative.coefficients.a &&
              positive.coefficients.a == null.coefficients.a);
        CHECK(positive.coefficients.b == -negative.coefficients.b &&
              positive.coefficients.c == negative.coefficients.c);
        CHECK(positive.unconstrained_sell_rate < null.unconstrained_sell_rate &&
              negative.unconstrained_sell_rate > null.unconstrained_sell_rate);
        CHECK(positive.coefficients.c < 0);
    }
}
void continuity() {
    for (double k : {0.0, .2, 1e12}) {
        const auto a = hj::solve({1, 2 * .25 * .25, k, .7}, 1);
        for (double x : {std::nextafter(.25, 0.0), std::nextafter(.25, 1.0)}) {
            const auto b = hj::solve({1, 2 * x * x, k, .7}, 1);
            CHECK(hjb_near(a.a, b.a, 5e-12) && hjb_near(a.b, b.b, 5e-12) &&
                  hjb_near(a.c, b.c, 5e-12));
        }
        const auto z = hj::solve({1, 0, k, .7}, 1), small = hj::solve({1, 1e-300, k, .7}, 1);
        CHECK(hjb_near(z.a, small.a) && hjb_near(z.b, small.b) && hjb_near(z.c, small.c));
    }
}
void ode() {
    for (double eta : {.1, 1.0})
        for (double r : {0.0, .1, 1.0})
            for (double k : {0.0, .2}) {
                const hj::Parameters p{eta, r, k, .7};
                const double t = .5, h = 1e-5;
                const auto c = hj::solve(p, t), minus = hj::solve(p, t - h),
                           plus = hj::solve(p, t + h);
                CHECK(hjb_near((plus.a - minus.a) / (2 * h), r - c.a * c.a / (2 * eta), 2e-8));
                CHECK(
                    hjb_near((plus.b - minus.b) / (2 * h), -p.drift - c.a * c.b / (2 * eta), 2e-8));
                CHECK(hjb_near((plus.c - minus.c) / (2 * h), -c.b * c.b / (4 * eta), 2e-8));
            }
}
struct PathState {
    double q{}, cost{};
};
PathState rhs(const hj::Parameters& p, double remaining, PathState s) {
    const auto v = hj::evaluate(p, std::max(0.0, remaining), s.q);
    CHECK(v.status == Status::ok);
    const double rate = v.unconstrained_sell_rate;
    return {-rate, p.eta * rate * rate + .5 * p.risk * s.q * s.q - p.drift * s.q};
}
PathState add(PathState a, PathState b, double dt) {
    return {a.q + b.q * dt, a.cost + b.cost * dt};
}
void path() {
    for (double q : {-2.0, 0.0, 2.0})
        for (double drift : {-.7, .7}) {
            const hj::Parameters p{.2, .3, .4, drift};
            constexpr unsigned n = 2048;
            constexpr double t = 1, dt = t / n;
            PathState s{q, 0};
            for (unsigned i = 0; i < n; ++i) {
                const double remaining = t - i * dt;
                const auto a = rhs(p, remaining, s),
                           b = rhs(p, remaining - dt / 2, add(s, a, dt / 2)),
                           c = rhs(p, remaining - dt / 2, add(s, b, dt / 2)),
                           d = rhs(p, remaining - dt, add(s, c, dt));
                s.q += dt * (a.q + 2 * b.q + 2 * c.q + d.q) / 6;
                s.cost += dt * (a.cost + 2 * b.cost + 2 * c.cost + d.cost) / 6;
            }
            const auto v = hj::evaluate(p, t, q);
            CHECK(hjb_near(s.cost + .5 * p.terminal * s.q * s.q, v.value, 2e-11));
            CHECK(std::abs(s.q) > 1e-6); // Finite terminal penalty is not hard completion.
        }
}
void limits() {
    CHECK(!hj::evaluate({1, 0, 0, 1}, 1, 1).sell_only_instantaneous);  // Positive alpha can buy.
    CHECK(!hj::evaluate({1, 0, 0, -1}, 1, 0).sell_only_instantaneous); // Cannot sell from flat.
    CHECK(!hj::evaluate({1, 0, 1, 0}, 1, -1).sell_only_instantaneous);
    CHECK(hj::evaluate({1, 0, 1, 0}, 1, 1).sell_only_instantaneous);
    CHECK(hj::evaluate({1, 0, 1, 0}, 1, 0).sell_only_instantaneous);
    const auto x = hj::evaluate({1, 0, 0, 1}, 1, 1);
    CHECK(x.unconstrained_sell_rate < 0); // Never silently projected to zero.
}
void matrix() {
    unsigned n{};
    for_each_hjb([&](unsigned id, const hj::Parameters& p, double t, double q) {
        const auto v = hj::evaluate(p, t, q);
        CHECK(v.status == Status::ok && v.coefficients.a >= 0 && v.coefficients.c <= 0);
        CHECK(std::isfinite(v.value) && std::isfinite(v.unconstrained_sell_rate));
        if (p.drift == 0)
            CHECK(v.coefficients.b == 0 && v.coefficients.c == 0);
        CHECK(id == ++n);
    });
    CHECK(n == 4494);
    std::cout << "profiles=" << n << '\n';
}
void m5() {
    unsigned nodes{};
    for (double eta : {.01, .1, 1.0, 10.0})
        for (double r : {0.0, .1, 2.0, 20.0})
            for (double k : {.01, .2, 2.0})
                for (double t : {.1, 1.0, 3.0}) {
                    kinetic_hjb::EngineConfig p{eta, 0,     r / 2, t,        k / 2,
                                                .1,  1e-12, 1e12,  1'000'000};
                    kinetic_hjb::detail::RiccatiSnapshot<129> snapshot{};
                    CHECK(kinetic_hjb::detail::build_snapshot_from_coefficients<
                          kinetic_hjb::SolverMethod::exact_frozen_coefficients>(p, eta, 1, 1, 1,
                                                                                snapshot));
                    for (unsigned j = 0; j < 129; ++j) {
                        const auto c = hj::solve({eta, r, k, 0}, t * j / 128);
                        CHECK(hjb_near(c.a, snapshot.a[j], 2e-12));
                        ++nodes;
                    }
                }
    std::cout << "M5_nodes=" << nodes << '\n';
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 2)
            throw std::runtime_error("group");
        const std::string_view g = argv[1];
        if (g == "domain")
            domain();
        else if (g == "terminal")
            terminal();
        else if (g == "zero")
            zero();
        else if (g == "drift")
            drift();
        else if (g == "continuity")
            continuity();
        else if (g == "ode")
            ode();
        else if (g == "path")
            path();
        else if (g == "limits")
            limits();
        else if (g == "matrix")
            matrix();
        else if (g == "m5")
            m5();
        else
            throw std::runtime_error("group");
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
