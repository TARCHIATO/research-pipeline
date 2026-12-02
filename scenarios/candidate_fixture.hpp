#pragma once
#include "oracle_fixture.hpp"
#include "research/hjb_candidate.hpp"
#include <memory>
namespace research::qualification {
namespace hc = hjb_candidate;
template <class F> void for_each_candidate_model(F&& f) {
    unsigned id{};
    for (double eta : {.2, 1.0})
        for (double r : {0.0, .3})
            for (double k : {0.0, .4})
                for (double mu : {-.7, .7}) {
                    OracleCase c{};
                    c.knots = {ho::Knot{0, eta, r, mu}, {1, eta, r, mu}, {}, {}};
                    c.terminal = k;
                    f(++id, c);
                }
    for (unsigned family = 1; family <= 4; ++family)
        for (double k : {0.0, .4, 2.0}) {
            auto c = variable_oracle(family);
            c.terminal = k;
            f(++id, c);
        }
    for (double k : {.4, 2.0}) {
        OracleCase c{};
        c.family = 5;
        c.knots = {ho::Knot{0, .2, 0, 0}, {1, 1, 0, 0}, {}, {}};
        c.terminal = k;
        f(++id, c);
    }
    OracleCase c{};
    c.family = 6;
    c.knots = {ho::Knot{0, .4, 0, .7}, {1, .4, 0, -.3}, {}, {}};
    f(++id, c);
}
template <class F> void candidate_queries(const OracleCase& c, F&& f) {
    for (std::size_t i = 0; i + 1 < c.count; ++i)
        for (double u : {0.0, .125, .25, .375, .5, .625, .75, .875, .137, .413, .827, .99})
            f(c.knots[i].time + (c.knots[i + 1].time - c.knots[i].time) * u);
    f(c.knots[c.count - 1].time);
}
inline hc::BuildRequest candidate_request(const OracleCase& c, std::uint32_t subdivisions = 32) {
    return {std::span(c.knots).first(c.count), c.terminal, subdivisions};
}
} // namespace research::qualification
