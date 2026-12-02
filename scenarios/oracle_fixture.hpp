#pragma once
#include "research/detail/twofold.hpp"
#include "research/hjb_oracle.hpp"
#include "research/informed_hjb.hpp"
#include <array>
#include <cmath>
#include <iomanip>
#include <ostream>
namespace research::qualification {
namespace ho = hjb_oracle;
namespace hd = hjb_oracle::detail;
struct OracleCase final {
    std::array<ho::Knot, 4> knots{};
    std::size_t count{2};
    double terminal{}, query{}, inventory{};
    unsigned family{};
};
inline ho::Request oracle_request(const OracleCase& c) {
    return {std::span(c.knots).first(c.count), c.terminal, c.query, c.inventory};
}
inline OracleCase variable_oracle(unsigned family) {
    OracleCase c{};
    c.family = family;
    c.count = 3;
    if (family == 1)
        c.knots = {ho::Knot{0, .4, .2, .8}, {.5, .4, .2, .4}, {1, .4, .2, 0}, {}};
    else if (family == 2)
        c.knots = {ho::Knot{0, .2, .3, .7}, {.5, .6, .3, .7}, {1, 1, .3, .7}, {}};
    else if (family == 3)
        c.knots = {ho::Knot{0, .4, 0, .7}, {.5, .6, 1.5, -.5}, {1, .25, .05, .2}, {}};
    else {
        c.count = 4;
        c.knots = {
            ho::Knot{0, .4, .2, .5}, {.125, .2, .7, .1}, {.8, .9, .05, -.4}, {2, .6, .5, .6}};
    }
    c.terminal = .4;
    return c;
}
template <class F> void for_each_oracle(F&& f) {
    unsigned id{};
    for (double eta : {.2, 1.0})
        for (double risk : {0.0, .3})
            for (double k : {0.0, .4})
                for (double mu : {-.7, .7})
                    for (double query : {0.0, .25, .5, 1.0})
                        for (double q : {-2.0, 0.0, 2.0}) {
                            OracleCase c{};
                            c.knots = {ho::Knot{0, eta, risk, mu}, {1, eta, risk, mu}, {}, {}};
                            c.terminal = k;
                            c.query = query;
                            c.inventory = q;
                            f(++id, c);
                        }
    for (unsigned family = 1; family <= 4; ++family)
        for (double k : {0.0, .4, 2.0})
            for (double factor : {0.0, .25, .5, .9, 1.0})
                for (double q : {-2.0, 0.0, 2.0}) {
                    auto c = variable_oracle(family);
                    c.terminal = k;
                    c.query = factor * c.knots[c.count - 1].time;
                    c.inventory = q;
                    f(++id, c);
                }
    for (double k : {.4, 2.0})
        for (double query : {0.0, .25, .5, 1.0})
            for (double q : {-2.0, 0.0, 2.0}) {
                OracleCase c{};
                c.family = 5;
                c.knots = {ho::Knot{0, .2, 0, 0}, {1, 1.0, 0, 0}, {}, {}};
                c.terminal = k;
                c.query = query;
                c.inventory = q;
                f(++id, c);
            }
    for (double query : {0.0, .25, .5, 1.0})
        for (double q : {-2.0, 0.0, 2.0}) {
            OracleCase c{};
            c.family = 6;
            c.knots = {ho::Knot{0, .4, 0, .7}, {1, .4, 0, -.3}, {}, {}};
            c.query = query;
            c.inventory = q;
            f(++id, c);
        }
}
inline double scalar(ho::Number a) {
    return a.high + a.low;
}
inline void oracle_row(std::ostream& o, unsigned id, const ho::Solution& s, bool header = false) {
    if (header) {
        o << "id,status,reason,a_hi,a_lo,b_hi,b_lo,c_hi,c_lo,value_hi,value_lo,gradient_hi,"
             "gradient_lo,rate_hi,rate_lo,rhs,accepted,rejected,segments,max_ratio,last_ratio,"
             "terminal,sell_only\n";
        return;
    }
    o << std::setprecision(17) << id << ',' << unsigned(s.status) << ',' << unsigned(s.reason);
    for (auto x : {s.a, s.b, s.c, s.value, s.gradient, s.unconstrained_sell_rate})
        o << ',' << x.high << ',' << x.low;
    o << ',' << s.rhs_evaluations << ',' << s.accepted_steps << ',' << s.rejected_steps << ','
      << s.segments << ',' << s.maximum_accepted_error_ratio << ',' << s.last_error_ratio << ','
      << s.at_terminal << ',' << s.sell_only_instantaneous << '\n';
}
} // namespace research::qualification
