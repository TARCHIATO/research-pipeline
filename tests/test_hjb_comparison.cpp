#include "../scenarios/comparison_fixture.hpp"
#include "research/informed_hjb.hpp"
#include <cfenv>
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
bool near(double a, double b, double tol = 2e-10) {
    return std::abs(a - b) <= tol * std::max({1., std::abs(a), std::abs(b)});
}
hm::Scenario scenario() {
    hm::Scenario s{.25, .5, 2, 1, 1, .5, 0, .5, 0, 0};
    s.target = hm::soft_residual(s);
    return s;
}
void domain() {
    hm::Workspace w{};
    CHECK(hm::build(w, {}).status == Status::invalid && !w.ready());
    CHECK(hm::sample(w, hm::Method::twap, 0).status == Status::wrong_state);
    const auto s = scenario();
    const auto input = native_input(s, 32);
    for (unsigned i = 0; i < 10; ++i) {
        auto bad = s;
        switch (i) {
        case 0:
            bad.eta = 0;
            break;
        case 1:
            bad.risk = -1;
            break;
        case 2:
            bad.terminal = 0;
            break;
        case 3:
            bad.inventory = -1;
            break;
        case 4:
            bad.horizon = 0;
            break;
        case 5:
            bad.model_begin = 5;
            break;
        case 6:
            bad.truth_end = std::numeric_limits<double>::quiet_NaN();
            break;
        case 7:
            bad.target = 2;
            break;
        case 8:
            bad.horizon = 3;
            break;
        default:
            bad.eta = .05;
            bad.risk = 2;
            bad.horizon = 2;
        }
        CHECK(hm::build(w, {bad, std::span(input.exact).first(33), std::span(input.rk4).first(33)})
                      .status == Status::invalid &&
              !w.ready());
    }
    CHECK(hm::build(w, {s, std::span(input.exact).first(18), std::span(input.rk4).first(18)})
              .status == Status::unsupported);
    CHECK(hm::build(w, {s, input.exact, std::span(input.rk4).first(33)}).status == Status::invalid);
}
void methods() {
    hm::Workspace w{};
    CHECK(comparison_build(w, scenario(), 32).status == Status::ok);
    for (unsigned m = 0; m < 9; ++m)
        CHECK(hm::sample(w, static_cast<hm::Method>(m), .5).status == Status::ok);
    CHECK(hm::sample(w, static_cast<hm::Method>(9), .5).status == Status::unsupported);
    CHECK(hm::sample(w, hm::Method::twap, -1).status == Status::invalid);
    CHECK(hm::sample(w, hm::Method::twap, 1.01).status == Status::stale);
    CHECK(hm::sample(w, hm::Method::twap, 1).at_terminal &&
          hm::sample(w, hm::Method::twap, 1).rate == 0);
}
void ownership() {
    hm::Workspace w{};
    auto s = scenario();
    auto in = native_input(s, 32);
    CHECK(hm::build(w, {s, std::span(in.exact).first(33), std::span(in.rk4).first(33)}).status ==
          Status::ok);
    const auto before = hm::sample(w, hm::Method::matched_exact, .5);
    in.exact.fill(0);
    CHECK(hm::sample(w, hm::Method::matched_exact, .5).inventory == before.inventory);
    CHECK(hm::build(w, {s, w.native_nodes(0), w.native_nodes(1)}).status == Status::ok);
    CHECK(hm::sample(w, hm::Method::matched_exact, .5).inventory == before.inventory);
    CHECK(hm::build(w, {}).status == Status::invalid && !w.ready() && w.nodes().empty());
}
void m5() {
    for (unsigned n : {16U, 32U, 64U, 128U}) {
        const auto s = scenario();
        const auto input = native_input(s, n);
        CHECK(input.ready);
        hm::Workspace w{};
        const auto b = comparison_build(w, s, n);
        CHECK(b.status == Status::ok && b.rhs == 4 * n);
        for (unsigned i = 0; i <= n; ++i) {
            const auto a = informed_hjb::solve({s.eta, s.risk, s.terminal, 0},
                                               s.horizon * (1 - static_cast<double>(i) / n));
            CHECK(a.status == Status::ok && near(input.exact[i], a.a, 1e-13));
        }
        unsigned query{};
        for (double t : {.137, .413, .827}) {
            const auto p = hm::sample(w, hm::Method::native_exact, t);
            const auto rk = hm::sample(w, hm::Method::native_rk4, t);
            CHECK(near(p.rate * 2 * s.eta / p.inventory, input.sampled_exact[query], 1e-13));
            CHECK(near(rk.rate * 2 * s.eta / rk.inventory, input.sampled_rk4[query++], 1e-13));
            const double h = s.horizon / n;
            const unsigned i = static_cast<unsigned>(t / h);
            const double A = input.exact[i] + (input.exact[i + 1] - input.exact[i]) * (t / h - i);
            CHECK(near(p.rate * 2 * s.eta / p.inventory, A, 1e-13));
        }
    }
}
void terminal() {
    hm::Workspace w{};
    auto s = scenario();
    for (double target : {s.target, 0., 1.}) {
        s.target = target;
        CHECK(comparison_build(w, s, 32).status == Status::ok);
        for (unsigned m = 2; m < 9; ++m) {
            const auto v = hm::measure(w, static_cast<hm::Method>(m));
            CHECK(v.status == Status::ok && v.comparable && near(v.terminal_inventory, target));
        }
        CHECK(hm::measure(w, hm::Method::native_exact).terminal_inventory > 0);
    }
    s.target = 0;
    CHECK(comparison_build(w, s, 32).status == Status::ok &&
          !hm::measure(w, hm::Method::native_exact).comparable);
}
void zero() {
    hm::Workspace w{};
    auto s = scenario();
    s.model_begin = s.model_end = s.truth_begin = s.truth_end = 0;
    CHECK(comparison_build(w, s, 64).status == Status::ok);
    const auto a = hm::measure(w, hm::Method::informed_exact),
               b = hm::measure(w, hm::Method::informed_rk4),
               c = hm::measure(w, hm::Method::truth_reference);
    CHECK(near(a.objective, c.objective, 1e-13) && near(a.objective, b.objective, 1e-8));
    CHECK(near(a.objective, hm::measure(w, hm::Method::candidate_replay).objective, 1e-8));
    s.risk = 0;
    s.target = 0;
    CHECK(comparison_build(w, s, 32).status == Status::ok);
    CHECK(near(hm::measure(w, hm::Method::informed_exact).objective,
               hm::measure(w, hm::Method::twap).objective, 1e-13));
}
void affine() {
    hm::Workspace w{};
    hm::Scenario s{1, 0, 1, 1, 1, 2, 0, 2, 0, 0};
    CHECK(comparison_build(w, s, 16).status == Status::ok);
    for (double t : {0., .125, .5, .875}) {
        const double q = 1 - t + .5 * t * (1 - t) - t * (1 - t * t) / 6;
        const auto e = hm::sample(w, hm::Method::informed_exact, t),
                   n = hm::sample(w, hm::Method::informed_rk4, t);
        CHECK(near(e.inventory, q, 1e-13) && near(e.inventory, n.inventory, 1e-13) &&
              near(e.rate, n.rate, 1e-12));
    }
}
void shooting() {
    hm::Workspace w{};
    const auto s = scenario();
    CHECK(comparison_build(w, s, 128).status == Status::ok);
    CHECK(std::abs(w.result().rk4_terminal_error) < 1e-13);
    CHECK(w.result().candidate_rhs == 513 && w.result().candidate_flow_rhs == 641 &&
          std::abs(w.result().candidate_terminal_error) < 1e-13);
    for (const auto& node : w.nodes()) {
        const auto v = hm::sample(w, hm::Method::informed_rk4, node.time);
        CHECK(near(v.inventory, node.inventory, 1e-13));
        if (node.time < s.horizon)
            CHECK(near(v.rate, -node.derivative, 1e-11));
    }
}
void quadrature() {
    hm::Workspace w{};
    CHECK(comparison_build(w, scenario(), 32).status == Status::ok);
    for (unsigned m = 0; m < 9; ++m) {
        const auto mode = static_cast<hm::Method>(m);
        const auto result = hm::measure(w, mode);
        CHECK(result.status == Status::ok && std::abs(result.quadrature_delta) < 1e-10);
        double integral{};
        constexpr unsigned n = 16384;
        const auto s = w.scenario();
        for (unsigned i = 0; i < n; ++i) {
            const double t = (static_cast<double>(i) + .5) * s.horizon / n;
            const auto p = hm::sample(w, mode, t);
            const double mu = s.truth_begin + (s.truth_end - s.truth_begin) * t / s.horizon;
            integral += (s.eta * p.rate * p.rate + .5 * s.risk * p.inventory * p.inventory -
                         mu * p.inventory) *
                        s.horizon / n;
        }
        CHECK(near(integral + result.terminal, result.objective, 1e-7));
    }
}
void misspecified() {
    hm::Workspace w{};
    hm::Scenario s{1, 0, 1, 1, 1, 2, 2, 0, 0, 0};
    CHECK(comparison_build(w, s, 32).status == Status::ok);
    const auto a = hm::measure(w, hm::Method::informed_exact),
               b = hm::measure(w, hm::Method::truth_reference);
    CHECK(a.objective > b.objective + .08);
    s.truth_begin = s.truth_end = -2;
    CHECK(comparison_build(w, s, 32).status == Status::ok);
    CHECK(hm::measure(w, hm::Method::informed_exact).objective >
          hm::measure(w, hm::Method::truth_reference).objective + .3);
    s.eta = .25;
    s.model_begin = s.model_end = 4;
    s.truth_begin = s.truth_end = 4;
    s.target = 0;
    CHECK(comparison_build(w, s, 32).status == Status::ok &&
          hm::measure(w, hm::Method::informed_exact).sampled_buying);
}
void convergence() {
    hm::Workspace w{};
    auto s = scenario();
    double previous = 1;
    for (unsigned n : {16U, 32U, 64U, 128U}) {
        CHECK(comparison_build(w, s, n).status == Status::ok);
        double error{};
        for (unsigned j = 0; j <= 4096; ++j) {
            const double t = static_cast<double>(j) / 4096;
            const auto a = hm::sample(w, hm::Method::informed_exact, t),
                       b = hm::sample(w, hm::Method::informed_rk4, t);
            error = std::max(error, std::abs(a.inventory - b.inventory));
            const auto c = hm::sample(w, hm::Method::candidate_replay, t);
            CHECK(c.status == Status::ok && std::abs(c.inventory - a.inventory) < 2e-5);
        }
        std::cout << "steps=" << n << " maximum_inventory_error=" << error << '\n';
        CHECK(error < previous / 8);
        previous = error;
    }
}
void matrix() {
    unsigned count{};
    hm::Workspace w{};
    for_each_comparison([&](unsigned id, unsigned, unsigned, double, const hm::Scenario& s) {
        count = id;
        CHECK(comparison_build(w, s, 32).status == Status::ok);
        const auto ref = hm::measure(w, hm::Method::truth_reference);
        for (unsigned m = 0; m < 9; ++m) {
            const auto v = hm::measure(w, static_cast<hm::Method>(m));
            CHECK(v.status == Status::ok);
            CHECK(near(v.objective, v.impact + v.risk + v.drift + v.terminal, 1e-13));
            if (m >= 2) {
                CHECK(v.comparable);
                CHECK(v.objective - ref.objective > -1e-7);
            }
        }
    });
    CHECK(count == 240);
    std::cout << "problems=" << count << '\n';
}
void rounding() {
    hm::Workspace w{};
    const auto s = scenario();
    auto in = native_input(s, 32);
    CHECK(comparison_build(w, s, 32).status == Status::ok);
    const int old = std::fegetround();
    (void)std::fesetround(FE_UPWARD);
    const auto a = hm::sample(w, hm::Method::informed_exact, .5);
    const auto b = hm::measure(w, hm::Method::twap);
    const auto c = hm::build(w, {s, std::span(in.exact).first(33), std::span(in.rk4).first(33)});
    (void)std::fesetround(old);
    CHECK(a.status == Status::invalid && b.status == Status::invalid &&
          c.status == Status::invalid && !w.ready());
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 2)
            throw std::runtime_error("group");
        const std::string_view g = argv[1];
        if (g == "domain")
            domain();
        else if (g == "methods")
            methods();
        else if (g == "ownership")
            ownership();
        else if (g == "m5")
            m5();
        else if (g == "terminal")
            terminal();
        else if (g == "zero")
            zero();
        else if (g == "affine")
            affine();
        else if (g == "shooting")
            shooting();
        else if (g == "quadrature")
            quadrature();
        else if (g == "misspecified")
            misspecified();
        else if (g == "convergence")
            convergence();
        else if (g == "matrix")
            matrix();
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
