#include "../scenarios/candidate_fixture.hpp"
#include <cfenv>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>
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
    auto grid = std::make_unique<hc::Grid>();
    auto c = variable_oracle(1);
    CHECK(hc::build(*grid, {}).status == Status::invalid && !grid->ready());
    CHECK(hc::evaluate(*grid, 0, 0).status == Status::wrong_state);
    auto r = candidate_request(c);
    CHECK(hc::build(*grid, r).status == Status::ok);
    const auto mode = std::fegetround();
    (void)std::fesetround(FE_UPWARD);
    const auto refused = hc::evaluate(*grid, 0, 0);
    (void)std::fesetround(mode);
    CHECK(refused.status == Status::invalid);
    for (unsigned i = 0; i < 8; ++i) {
        auto bad = r;
        auto copy = c;
        switch (i) {
        case 0:
            bad.subdivisions = 0;
            break;
        case 1:
            bad.subdivisions = 257;
            break;
        case 2:
            bad.rhs_budget = 0;
            break;
        case 3:
            bad.terminal = -1;
            break;
        case 4:
            copy.knots[1].time = 0;
            bad = candidate_request(copy);
            break;
        case 5:
            copy.knots[1].eta = 0;
            bad = candidate_request(copy);
            break;
        case 6:
            copy.knots[1].risk = -1;
            bad = candidate_request(copy);
            break;
        default:
            copy.knots[1].drift = std::numeric_limits<double>::quiet_NaN();
            bad = candidate_request(copy);
            break;
        }
        CHECK(hc::build(*grid, bad).status == Status::invalid && !grid->ready() &&
              grid->nodes().empty());
    }
}
void terminal() {
    auto g = std::make_unique<hc::Grid>();
    auto c = variable_oracle(4);
    CHECK(hc::build(*g, candidate_request(c)).status == Status::ok);
    auto v = hc::evaluate(*g, 2, 2);
    CHECK(v.status == Status::ok && v.at_terminal && !v.sell_only_instantaneous);
    CHECK(v.a == c.terminal && v.b == 0 && v.c == 0 && v.linear_fallbacks == 0);
    CHECK(hc::evaluate(*g, 2.01, 2).status == Status::stale &&
          hc::evaluate(*g, -.1, 2).status == Status::invalid);
    CHECK(hc::evaluate(*g, 0, 1e7).status == Status::invalid);
    CHECK(hc::evaluate(*g, 0, 2, static_cast<hc::Interpolation>(2)).status == Status::unsupported);
}
void nodes() {
    auto g = std::make_unique<hc::Grid>();
    auto c = variable_oracle(3);
    auto result = hc::build(*g, candidate_request(c, 64));
    CHECK(result.status == Status::ok && result.nodes == 129 && result.rhs_evaluations == 513 &&
          result.required_rhs == 513);
    bool middle{};
    double last = -1;
    for (const auto& n : g->nodes()) {
        CHECK(n.time > last);
        last = n.time;
        middle = middle || n.time == .5;
        auto req = oracle_request(c);
        req.query = n.time;
        const auto ref = ho::solve(req);
        CHECK(ref.status == Status::ok);
        CHECK(std::abs(n.a - scalar(ref.a)) < 1e-7 && std::abs(n.b - scalar(ref.b)) < 1e-7 &&
              std::abs(n.c - scalar(ref.c)) < 1e-7);
        for (auto mode : {hc::Interpolation::linear, hc::Interpolation::hermite}) {
            const auto e = hc::evaluate(*g, n.time, 0, mode);
            CHECK(e.status == Status::ok && e.a == n.a && e.b == n.b && e.c == n.c &&
                  e.linear_fallbacks == 0);
        }
    }
    CHECK(middle);
}
void interpolation() {
    auto g = std::make_unique<hc::Grid>();
    OracleCase c{};
    c.knots = {ho::Knot{0, .4, 0, .7}, {1, .4, 0, .7}, {}, {}};
    CHECK(hc::build(*g, candidate_request(c, 8)).status == Status::ok);
    for (double t : {.137, .413, .827}) {
        const auto exact = informed_hjb::evaluate({.4, 0, 0, .7}, 1 - t, 2);
        const auto h = hc::evaluate(*g, t, 2);
        const auto l = hc::evaluate(*g, t, 2, hc::Interpolation::linear);
        CHECK(h.status == Status::ok && h.linear_fallbacks == 0 &&
              std::abs(h.value - exact.value) < 1e-13);
        CHECK(std::abs(l.value - exact.value) > 1e-6);
    }
}
void fallback() {
    auto g = std::make_unique<hc::Grid>();
    OracleCase c{};
    c.knots = {ho::Knot{0, .4, 0, .7}, {1, .4, 0, 0}, {}, {}};
    CHECK(hc::build(*g, candidate_request(c, 8)).status == Status::ok);
    const auto h = hc::evaluate(*g, .99, 0),
               l = hc::evaluate(*g, .99, 0, hc::Interpolation::linear);
    CHECK(h.status == Status::ok && (h.linear_fallbacks & 2U) && h.c == l.c && h.c <= 0);
    CHECK(h.b != l.b); // Only C falls back; B keeps cubic accuracy.
}
void budget() {
    auto g = std::make_unique<hc::Grid>();
    auto c = variable_oracle(4);
    auto r = candidate_request(c, 32);
    const auto required = 4 * 3 * 32 + 1;
    r.rhs_budget = required;
    const auto exact = hc::build(*g, r);
    CHECK(exact.status == Status::ok && exact.rhs_evaluations == required);
    --r.rhs_budget;
    const auto denied = hc::build(*g, r);
    CHECK(denied.status == Status::capacity && denied.reason == hc::Reason::budget &&
          denied.rhs_evaluations == 0 && !g->ready());
}
void capacity() {
    auto g = std::make_unique<hc::Grid>();
    std::array<ho::Knot, 65> k{};
    for (std::size_t i = 0; i < k.size(); ++i)
        k[i] = {static_cast<double>(i), 1, 0, 0};
    hc::BuildRequest r{k, 0, 64};
    const auto s = hc::build(*g, r);
    CHECK(s.status == Status::ok && s.nodes == 4097 && s.rhs_evaluations == 16385);
    r.subdivisions = 65;
    const auto refused = hc::build(*g, r);
    CHECK(refused.status == Status::capacity && refused.reason == hc::Reason::capacity &&
          !g->ready());
}
void numerical() {
    auto g = std::make_unique<hc::Grid>();
    std::array<ho::Knot, 2> k{{{0, 1e-6, 0, 0}, {1, 1e-6, 0, 0}}};
    const auto s = hc::build(*g, {k, 1e6, 1});
    CHECK(s.status == Status::infeasible && s.reason == hc::Reason::numerical && !g->ready());
    CHECK(hc::evaluate(*g, 0, 1).status == Status::wrong_state);
    k = {ho::Knot{0, 1, 0, 0}, {std::nextafter(0.0, 1.0), 1, 0, 0}};
    const auto too_small = hc::build(*g, {k, 0, 1});
    CHECK(too_small.status == Status::unavailable && too_small.reason == hc::Reason::resolution &&
          !g->ready());
}
void refinement() {
    auto g = std::make_unique<hc::Grid>();
    auto c = variable_oracle(4);
    double previous = 1;
    const auto ref = ho::solve(oracle_request(c));
    CHECK(ref.status == Status::ok);
    for (auto n : {8U, 16U, 32U, 64U, 128U}) {
        CHECK(hc::build(*g, candidate_request(c, n)).status == Status::ok);
        const auto v = hc::evaluate(*g, 0, 0);
        const double error = std::abs(v.a - scalar(ref.a));
        CHECK(error < previous / 8);
        previous = error;
    }
}
void signs() {
    auto g = std::make_unique<hc::Grid>();
    auto c = variable_oracle(1);
    CHECK(hc::build(*g, candidate_request(c, 64)).status == Status::ok);
    const auto v = hc::evaluate(*g, 0, 0);
    CHECK(v.status == Status::ok && v.unconstrained_sell_rate < 0 && !v.sell_only_instantaneous);
    for (std::size_t i = 0; i < c.count; ++i)
        c.knots[i].drift = -c.knots[i].drift;
    CHECK(hc::build(*g, candidate_request(c, 64)).status == Status::ok);
    const auto w = hc::evaluate(*g, 0, 0);
    CHECK(w.unconstrained_sell_rate > 0 && !w.sell_only_instantaneous);
}
void ownership() {
    auto g = std::make_unique<hc::Grid>();
    auto c = variable_oracle(4);
    CHECK(hc::build(*g, candidate_request(c)).status == Status::ok);
    const auto owned = g->curve();
    const auto self = hc::build(*g, {owned, c.terminal, 64});
    CHECK(self.status == Status::ok && g->curve().data() == owned.data() &&
          g->nodes().size() == 193);
    const auto a = hc::evaluate(*g, .413, 2);
    const std::vector<hc::Node> saved(g->nodes().begin(), g->nodes().end());
    c.knots[0].eta = 0;
    const auto b = hc::evaluate(*g, .413, 2);
    CHECK(a.value == b.value && a.unconstrained_sell_rate == b.unconstrained_sell_rate);
    CHECK(std::equal(saved.begin(), saved.end(), g->nodes().begin()));
    CHECK(hc::build(*g, candidate_request(c)).status == Status::invalid && !g->ready() &&
          g->curve().empty());
}
void matrix() {
    auto g = std::make_unique<hc::Grid>();
    unsigned models{}, evaluations{};
    for_each_candidate_model([&](unsigned id, const OracleCase& c) {
        for (auto n : {8U, 16U, 32U, 64U, 128U}) {
            CHECK(hc::build(*g, candidate_request(c, n)).status == Status::ok);
            candidate_queries(c, [&](double t) {
                for (double q : {-2.0, 0.0, 2.0})
                    for (auto mode : {hc::Interpolation::linear, hc::Interpolation::hermite}) {
                        const auto result = hc::evaluate(*g, t, q, mode);
                        CHECK(result.status == Status::ok && result.a >= 0 && result.c <= 0);
                        ++evaluations;
                    }
            });
        }
        models = id;
    });
    CHECK(models == 31);
    std::cout << "models=" << models << " evaluations=" << evaluations << '\n';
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
        else if (g == "nodes")
            nodes();
        else if (g == "interpolation")
            interpolation();
        else if (g == "fallback")
            fallback();
        else if (g == "budget")
            budget();
        else if (g == "capacity")
            capacity();
        else if (g == "numerical")
            numerical();
        else if (g == "refinement")
            refinement();
        else if (g == "signs")
            signs();
        else if (g == "ownership")
            ownership();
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
