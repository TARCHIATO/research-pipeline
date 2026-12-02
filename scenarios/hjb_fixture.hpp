#pragma once
#include "research/informed_hjb.hpp"
#include <array>
#include <cmath>
#include <iomanip>
#include <ostream>
namespace research::qualification {
namespace hj = informed_hjb;
inline bool hjb_near(double a, double b, double tolerance = 2e-12) {
    return std::isfinite(a) && std::isfinite(b) &&
           std::abs(a - b) <= tolerance * std::max(1.0, std::abs(b));
}
template <class F> void for_each_hjb(F&& f) {
    unsigned id{};
    for (double eta : {1e-4, .1, 1.0, 1e4})
        for (double risk : {0.0, 1e-10, .02, 1.0, 100.0})
            for (double terminal : {0.0, .01, 1.0, 1e6})
                for (double drift : {-.7, 0.0, .7})
                    for (double t : {0.0, 1e-6, .1, 1.0, 30.0, 1e6})
                        for (double q : {-2.0, 0.0, 2.0})
                            f(++id, hj::Parameters{eta, risk, terminal, drift}, t, q);
    // Qualified domain edges and very small nonzero risk are separate profiles.
    for (double eta : {1e-12, 1e12})
        for (double risk : {0.0, 1e-300, 1e12})
            for (double terminal : {0.0, 1e12})
                for (double drift : {-1e12, 1e12})
                    for (double t : {1e-6, 1e6})
                        for (double q : {-1e9, 0.0, 1e9})
                            f(++id, hj::Parameters{eta, risk, terminal, drift}, t, q);
    for (double x : {std::nextafter(.25, 0.0), .25, std::nextafter(.25, 1.0), .249999, .250001})
        for (double terminal : {0.0, .2, 1e12})
            for (double drift : {-.7, .7})
                f(++id, hj::Parameters{1, 2 * x * x, terminal, drift}, 1.0, 2.0);
}
inline void hjb_row(std::ostream& o, unsigned id, const hj::Parameters& p, double t, double q,
                    bool header = false) {
    if (header) {
        o << "id,eta,risk,terminal,drift,remaining,inventory,status,a,b,c,value,gradient,sell_rate,"
             "at_terminal,sell_only_instantaneous\n";
        return;
    }
    const auto v = hj::evaluate(p, t, q);
    o << std::setprecision(17) << id << ',' << p.eta << ',' << p.risk << ',' << p.terminal << ','
      << p.drift << ',' << t << ',' << q << ',' << unsigned(v.status) << ',' << v.coefficients.a
      << ',' << v.coefficients.b << ',' << v.coefficients.c << ',' << v.value << ','
      << v.inventory_gradient << ',' << v.unconstrained_sell_rate << ',' << v.at_terminal << ','
      << v.sell_only_instantaneous << '\n';
}
} // namespace research::qualification
