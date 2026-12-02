#include "../scenarios/oracle_fixture.hpp"
#include <cfenv>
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
void precision() {
    const auto a = hd::sub(hd::add({1, 0}, {1e-20, 0}), {1, 0});
    CHECK(a.high == 1e-20 && a.low == 0);
    const double tiny = std::ldexp(1.0, -53);
    const auto p = hd::mul({1, tiny}, {1, -tiny});
    CHECK(p.high == 1 && p.low == -tiny * tiny);
    const auto q = hd::div({1, 0}, {3, 0});
    const auto rem = hd::sub(hd::mul(q, {3, 0}), {1, 0});
    CHECK(hd::magnitude(rem) < 1e-31 && q.low != 0);
    const auto cancellation = hd::sub({1, 1e-20}, {1, 0});
    CHECK(cancellation.high == 1e-20);
}
void domain() {
    auto c = variable_oracle(1);
    auto r = oracle_request(c);
    CHECK(ho::solve({}).status == Status::invalid);
    const auto original_round = std::fegetround();
    (void)std::fesetround(FE_UPWARD);
    const auto unsupported_round = ho::solve(r);
    (void)std::fesetround(original_round);
    CHECK(unsupported_round.status == Status::invalid && unsupported_round.rhs_evaluations == 0);
    for (unsigned i = 0; i < 9; ++i) {
        auto bad = r;
        auto copy = c;
        switch (i) {
        case 0:
            bad.query = -1;
            break;
        case 1:
            bad.query = 2;
            break;
        case 2:
            bad.terminal = -1;
            break;
        case 3:
            bad.inventory = 1e7;
            break;
        case 4:
            bad.relative_tolerance = 1e-30;
            break;
        case 5:
            bad.rhs_budget = 0;
            break;
        case 6:
            copy.knots[1].time = 0;
            bad = oracle_request(copy);
            break;
        case 7:
            copy.knots[1].eta = 0;
            bad = oracle_request(copy);
            break;
        default:
            copy.knots[1].drift = std::numeric_limits<double>::quiet_NaN();
            bad = oracle_request(copy);
            break;
        }
        const auto s = ho::solve(bad);
        CHECK(s.status == Status::invalid && s.rhs_evaluations == 0);
    }
}
void terminal() {
    auto c = variable_oracle(4);
    c.query = 2;
    c.inventory = 2;
    const auto s = ho::solve(oracle_request(c));
    CHECK(s.status == Status::ok && s.at_terminal && !s.sell_only_instantaneous &&
          s.rhs_evaluations == 0);
    CHECK(s.a.high == c.terminal && hd::zero(s.b) && hd::zero(s.c));
    CHECK(std::abs(scalar(s.value) - .8) < 1e-15);
}
void constant() {
    for (double eta : {.2, 1.0})
        for (double r : {0.0, .3})
            for (double k : {0.0, .4})
                for (double mu : {-.7, .7}) {
                    OracleCase c{};
                    c.knots = {ho::Knot{0, eta, r, mu}, {1, eta, r, mu}, {}, {}};
                    c.terminal = k;
                    c.inventory = 2;
                    const auto s = ho::solve(oracle_request(c));
                    const auto ref = informed_hjb::evaluate({eta, r, k, mu}, 1, 2);
                    CHECK(s.status == Status::ok);
                    CHECK(std::abs(scalar(s.a) - ref.coefficients.a) < 1e-12 &&
                          std::abs(scalar(s.b) - ref.coefficients.b) < 1e-12 &&
                          std::abs(scalar(s.c) - ref.coefficients.c) < 1e-12);
                    CHECK(s.maximum_accepted_error_ratio <= 1 && s.rhs_evaluations <= 200000);
                }
}
void variable() {
    for (unsigned family = 1; family <= 4; ++family) {
        auto c = variable_oracle(family);
        c.inventory = 2;
        const auto s = ho::solve(oracle_request(c));
        CHECK(s.status == Status::ok && s.segments == c.count - 1 && s.accepted_steps > 0);
        CHECK(!hd::negative(s.a) && !hd::negative(hd::neg(s.c)));
    }
}
void knots() {
    std::array<ho::Knot, 66> limit{};
    for (std::size_t i = 0; i < limit.size(); ++i)
        limit[i] = {static_cast<double>(i), 1, 0, 0};
    ho::Request maximum{std::span(limit).first(65), 0, 0, 0};
    const auto full = ho::solve(maximum);
    CHECK(full.status == Status::ok && full.segments == 64 && full.rhs_evaluations == 960);
    maximum.knots = limit;
    CHECK(ho::solve(maximum).status == Status::invalid);
    auto c = variable_oracle(4);
    c.query = .8;
    const auto s = ho::solve(oracle_request(c));
    CHECK(s.status == Status::ok && s.segments == 1);
    c.query = .125;
    const auto t = ho::solve(oracle_request(c));
    CHECK(t.status == Status::ok && t.segments == 2);
    std::array<ho::Knot, 5> split{
        {{0, .4, .2, 1}, {.25, .4, .2, .75}, {.5, .4, .2, .5}, {.75, .4, .2, .25}, {1, .4, .2, 0}}};
    auto simple = variable_oracle(1);
    simple.knots[0].drift = 1;
    simple.knots[1].drift = .5;
    auto a = ho::solve(oracle_request(simple));
    ho::Request request{split, .4, 0, 0};
    auto b = ho::solve(request);
    CHECK(a.status == Status::ok && b.status == Status::ok);
    CHECK(hd::magnitude(hd::sub(a.a, b.a)) < 1e-17 && hd::magnitude(hd::sub(a.b, b.b)) < 1e-17 &&
          hd::magnitude(hd::sub(a.c, b.c)) < 1e-17);
}
void budget() {
    auto c = variable_oracle(4);
    for (auto budget : {1U, 7U, 33U}) {
        auto r = oracle_request(c);
        r.rhs_budget = budget;
        const auto s = ho::solve(r);
        CHECK(s.status == Status::capacity && s.reason == ho::Reason::budget &&
              s.rhs_evaluations <= budget && hd::zero(s.a));
    }
    auto r = oracle_request(c);
    r.absolute_tolerance = r.relative_tolerance = 1e-28;
    r.rhs_budget = 128;
    const auto s = ho::solve(r);
    CHECK(s.status == Status::capacity && s.rhs_evaluations <= 128);
}
void refinement() {
    auto c = variable_oracle(4);
    auto r = oracle_request(c);
    const auto ordinary = ho::solve(r);
    r.absolute_tolerance = 1e-26;
    r.relative_tolerance = 1e-24;
    const auto strict = ho::solve(r);
    CHECK(ordinary.status == Status::ok && strict.status == Status::ok);
    CHECK(hd::magnitude(hd::sub(ordinary.a, strict.a)) < 1e-17 &&
          hd::magnitude(hd::sub(ordinary.b, strict.b)) < 1e-17 &&
          hd::magnitude(hd::sub(ordinary.c, strict.c)) < 1e-17);
}
void signs() {
    auto c = variable_oracle(1);
    c.inventory = 0;
    const auto s = ho::solve(oracle_request(c));
    CHECK(s.status == Status::ok && hd::negative(s.unconstrained_sell_rate) &&
          !s.sell_only_instantaneous);
    for (std::size_t i = 0; i < c.count; ++i)
        c.knots[i].drift = -c.knots[i].drift;
    const auto t = ho::solve(oracle_request(c));
    CHECK(t.status == Status::ok && !hd::negative(t.unconstrained_sell_rate) &&
          !t.sell_only_instantaneous);
    CHECK(hd::magnitude(hd::sub(s.a, t.a)) < 1e-25 && hd::magnitude(hd::add(s.b, t.b)) < 1e-25 &&
          hd::magnitude(hd::sub(s.c, t.c)) < 1e-25);
}
void matrix() {
    unsigned n{};
    for_each_oracle([&](unsigned id, const OracleCase& c) {
        const auto s = ho::solve(oracle_request(c));
        if (s.status != Status::ok)
            throw std::runtime_error("profile " + std::to_string(id) + " status " +
                                     std::to_string(unsigned(s.status)) + " rhs " +
                                     std::to_string(s.rhs_evaluations));
        CHECK(s.maximum_accepted_error_ratio <= 1 && s.rhs_evaluations <= 200000);
        n = id;
    });
    CHECK(n == 408);
    std::cout << "profiles=" << n << '\n';
}
void readonly() {
    auto c = variable_oracle(3);
    const auto before = c.knots;
    const auto a = ho::solve(oracle_request(c)), b = ho::solve(oracle_request(c));
    CHECK(c.knots == before && a.a == b.a && a.b == b.b && a.c == b.c &&
          a.rhs_evaluations == b.rhs_evaluations);
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 2)
            throw std::runtime_error("group");
        const std::string_view g = argv[1];
        if (g == "precision")
            precision();
        else if (g == "domain")
            domain();
        else if (g == "terminal")
            terminal();
        else if (g == "constant")
            constant();
        else if (g == "variable")
            variable();
        else if (g == "knots")
            knots();
        else if (g == "budget")
            budget();
        else if (g == "refinement")
            refinement();
        else if (g == "signs")
            signs();
        else if (g == "matrix")
            matrix();
        else if (g == "readonly")
            readonly();
        else
            throw std::runtime_error("group");
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
