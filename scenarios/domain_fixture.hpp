#pragma once
#include "research/hjb_domain.hpp"
#include <initializer_list>
namespace research::qualification {
namespace hd = hjb_domain;
template <class F> void for_each_domain_policy(F&& f) {
    unsigned id{};
    for (double eta : {.25, 1., 4.})
        for (double q : {0., 1., 4.})
            for (double t : {0., .25, 1., 2.})
                for (double k : {0., .5, 4.})
                    for (double mu : {-32., -4., 0., 4., 32.}) {
                        const hd::Scenario s{eta, k, mu, q, t};
                        for (auto m : {hd::Mandate::soft_terminal, hd::Mandate::hard_completion})
                            f(++id, hd::sell_only_reference(s, m));
                        if (k == 0)
                            f(++id, hd::projected_zero_terminal(s));
                    }
    // Same soft problem and both complete: clipping has strictly higher objective.
    const hd::Scenario counter{1, 0, -16, 1, 1};
    f(++id, hd::sell_only_reference(counter));
    f(++id, hd::projected_zero_terminal(counter));
}
template <class F> void domain_queries(const hd::Policy& p, F&& f) {
    for (unsigned i = 0; i <= 32; ++i)
        f(p.scenario.horizon * static_cast<double>(i) / 32);
    for (double t : {p.start, (p.start + p.end) / 2, p.end})
        f(t);
}
} // namespace research::qualification
