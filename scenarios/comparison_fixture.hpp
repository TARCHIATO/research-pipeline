#pragma once
#include "kinetic_hjb/riccati.hpp"
#include "research/hjb_comparison.hpp"
#include <algorithm>
#include <initializer_list>
namespace research::qualification {
namespace hm = hjb_comparison;
struct NativeInput final {
    std::array<double, hm::capacity> exact{}, rk4{};
    std::array<double, 3> sampled_exact{}, sampled_rk4{};
    bool ready{};
};
template <std::size_t N> NativeInput native_input_n(const hm::Scenario& s) {
    kinetic_hjb::EngineConfig c{};
    c.time_horizon_seconds = s.horizon;
    c.terminal_penalty = s.terminal / 2;
    c.risk_aversion = s.risk / 2;
    kinetic_hjb::detail::RiccatiSnapshot<N> e{}, r{};
    NativeInput out{};
    out.ready = kinetic_hjb::detail::build_exact_snapshot_from_coefficients(c, s.eta, 1, 1, 1, e) &&
                kinetic_hjb::detail::build_rk4_snapshot_from_coefficients(c, s.eta, 1, 1, 1, r);
    if (out.ready)
        for (std::size_t i = 0; i < N; ++i) {
            out.exact[i] = e.a[N - 1 - i];
            out.rk4[i] = r.a[N - 1 - i];
        }
    if (out.ready) {
        constexpr std::array<double, 3> times{.137, .413, .827};
        for (unsigned i = 0; i < 3; ++i) {
            out.sampled_exact[i] = kinetic_hjb::detail::interpolate_a(e, times[i], s.horizon);
            out.sampled_rk4[i] = kinetic_hjb::detail::interpolate_a(r, times[i], s.horizon);
        }
    }
    return out;
}
inline NativeInput native_input(const hm::Scenario& s, unsigned n) {
    switch (n) {
    case 16:
        return native_input_n<17>(s);
    case 32:
        return native_input_n<33>(s);
    case 64:
        return native_input_n<65>(s);
    case 128:
        return native_input_n<129>(s);
    default:
        return {};
    }
}
inline hm::BuildResult comparison_build(hm::Workspace& w, const hm::Scenario& s, unsigned n) {
    auto input = native_input(s, n);
    if (!input.ready)
        return {Status::unavailable};
    return hm::build(w,
                     {s, std::span(input.exact).first(n + 1), std::span(input.rk4).first(n + 1)});
}
template <class F> void for_each_comparison(F&& f) {
    unsigned id{};
    for (double eta : {.25, 1.})
        for (double risk : {0., .5})
            for (double k : {.5, 2.})
                for (double amplitude : {-2., .5, 2.})
                    for (unsigned family = 1; family <= 5; ++family)
                        for (unsigned mandate = 0; mandate < 2; ++mandate) {
                            hm::Scenario s{eta, risk, k, 1, 1};
                            if (family != 1) {
                                s.model_begin = amplitude;
                                s.model_end = family == 3 ? 0 : amplitude;
                                if (family < 4) {
                                    s.truth_begin = s.model_begin;
                                    s.truth_end = s.model_end;
                                } else if (family == 5)
                                    s.truth_begin = s.truth_end = -amplitude;
                            }
                            s.target = mandate == 0 ? hm::soft_residual(s) : 0;
                            f(++id, family, mandate, amplitude, s);
                        }
}
} // namespace research::qualification
