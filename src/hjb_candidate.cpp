#include "research/hjb_candidate.hpp"
#include <algorithm>
#include <cfenv>
#include <cmath>
namespace research::hjb_candidate {
namespace {
using State = std::array<double, 3>;
struct Parameters {
    double eta{}, risk{}, drift{};
};
Parameters parameters(const hjb_oracle::Knot& left, const hjb_oracle::Knot& right,
                      double t) noexcept {
    if (t == left.time)
        return {left.eta, left.risk, left.drift};
    if (t == right.time)
        return {right.eta, right.risk, right.drift};
    const double u = (t - left.time) / (right.time - left.time);
    return {left.eta + (right.eta - left.eta) * u, left.risk + (right.risk - left.risk) * u,
            left.drift + (right.drift - left.drift) * u};
}
bool finite(const State& s) noexcept {
    return std::isfinite(s[0]) && std::isfinite(s[1]) && std::isfinite(s[2]);
}
bool rhs(Parameters p, const State& y, State& f, BuildResult& result,
         const BuildRequest& r) noexcept {
    if (result.rhs_evaluations == r.rhs_budget)
        return false;
    ++result.rhs_evaluations;
    if (!finite(y) || y[0] < 0 || !std::isfinite(p.eta) || p.eta <= 0 || p.risk < 0)
        return false;
    const double inv = 1 / (2 * p.eta);
    f = {p.risk - y[0] * y[0] * inv, -p.drift - y[0] * y[1] * inv, -.5 * y[1] * y[1] * inv};
    return finite(f);
}
State add(const State& a, const State& b, double h) noexcept {
    return {a[0] + h * b[0], a[1] + h * b[1], a[2] + h * b[2]};
}
bool valid(const BuildRequest& r) noexcept {
    if (std::fegetround() != FE_TONEAREST || r.knots.size() < 2 ||
        r.knots.size() > hjb_oracle::knot_capacity || r.knots.front().time != 0 ||
        !std::isfinite(r.terminal) || r.terminal < 0 || r.terminal > 1e6 || !r.subdivisions ||
        r.subdivisions > 256 || !r.rhs_budget || r.rhs_budget > 1'000'000)
        return false;
    double last = -1;
    for (const auto& k : r.knots) {
        if (!std::isfinite(k.time) || k.time < 0 || k.time > 1e4 || k.time <= last ||
            !std::isfinite(k.eta) || k.eta < 1e-6 || k.eta > 1e6 || !std::isfinite(k.risk) ||
            k.risk < 0 || k.risk > 1e6 || !std::isfinite(k.drift) || std::abs(k.drift) > 1e6)
            return false;
        last = k.time;
    }
    return true;
}
Node node(double t, const State& y, const State& f, std::uint32_t segment) noexcept {
    return {t, y[0], y[1], y[2], -f[0], -f[1], -f[2], segment};
}
} // namespace
BuildResult build(Grid& grid, const BuildRequest& r) noexcept {
    grid.count_ = grid.knots_ = 0;
    BuildResult out{};
    if (!valid(r)) {
        out.status = Status::invalid;
        return out;
    }
    const auto cells = (r.knots.size() - 1) * r.subdivisions;
    if (cells + 1 > node_capacity) {
        out.status = Status::capacity;
        out.reason = Reason::capacity;
        return out;
    }
    out.required_rhs = static_cast<std::uint32_t>(4 * cells + 1);
    if (r.rhs_budget < out.required_rhs) {
        out.status = Status::capacity;
        out.reason = Reason::budget;
        return out;
    }
    // A caller may refine the grid using its own captured curve view.
    if (r.knots.data() != grid.curve_.data())
        std::copy(r.knots.begin(), r.knots.end(), grid.curve_.begin());
    State y{r.terminal, 0, 0}, f{};
    std::size_t index = cells;
    auto segment = r.knots.size() - 2;
    double t = r.knots.back().time;
    if (!rhs(parameters(r.knots[segment], r.knots[segment + 1], t), y, f, out, r)) {
        out.status = Status::infeasible;
        out.reason = Reason::numerical;
        return out;
    }
    grid.nodes_[index] = node(t, y, f, static_cast<std::uint32_t>(segment));
    for (std::size_t k = r.knots.size() - 1; k > 0; --k) {
        const auto& left = r.knots[k - 1];
        const auto& right = r.knots[k];
        for (std::uint32_t j = r.subdivisions; j > 0; --j) {
            out.bad_cell = static_cast<std::uint32_t>(index - 1);
            const double end = j == 1 ? left.time
                                      : left.time + (right.time - left.time) *
                                                        static_cast<double>(j - 1) / r.subdivisions;
            const double h = t - end, mid = end + h / 2;
            if (!(end < mid && mid < t)) {
                out.status = Status::unavailable;
                out.reason = Reason::resolution;
                return out;
            }
            const State k1 = f;
            State k2{}, k3{}, k4{};
            const auto middle = parameters(left, right, mid),
                       endpoint = parameters(left, right, end);
            if (!rhs(middle, add(y, k1, h / 2), k2, out, r) ||
                !rhs(middle, add(y, k2, h / 2), k3, out, r) ||
                !rhs(endpoint, add(y, k3, h), k4, out, r)) {
                out.status = Status::infeasible;
                out.reason = Reason::numerical;
                return out;
            }
            State next{};
            for (unsigned m = 0; m < 3; ++m)
                next[m] = y[m] + h * (k1[m] + 2 * k2[m] + 2 * k3[m] + k4[m]) / 6;
            if (!finite(next) || next[0] < 0 || next[2] > 0 || !rhs(endpoint, next, f, out, r)) {
                out.status = Status::infeasible;
                out.reason = Reason::numerical;
                return out;
            }
            y = next;
            t = end;
            --index;
            grid.nodes_[index] = node(t, y, f, static_cast<std::uint32_t>(k - 1));
        }
    }
    grid.count_ = cells + 1;
    grid.knots_ = r.knots.size();
    out.nodes = static_cast<std::uint32_t>(grid.count_);
    out.status = Status::ok;
    out.reason = Reason::ready;
    out.bad_cell = 0;
    return out;
}
Evaluation evaluate(const Grid& g, double t, double q, Interpolation mode) noexcept {
    Evaluation out{};
    if (!g.ready()) {
        out.status = Status::wrong_state;
        return out;
    }
    if (std::fegetround() != FE_TONEAREST || !std::isfinite(t) || !std::isfinite(q) ||
        std::abs(q) > 1e6) {
        out.status = Status::invalid;
        out.reason = Reason::input;
        return out;
    }
    if (mode != Interpolation::linear && mode != Interpolation::hermite) {
        out.status = Status::unsupported;
        out.reason = Reason::input;
        return out;
    }
    if (t < 0 || t > g.nodes_[g.count_ - 1].time) {
        out.status = t < 0 ? Status::invalid : Status::stale;
        out.reason = Reason::range;
        return out;
    }
    std::size_t lo = 0, hi = g.count_ - 1;
    while (lo < hi) {
        const auto mid = lo + (hi - lo + 1) / 2;
        if (g.nodes_[mid].time <= t)
            lo = mid;
        else
            hi = mid - 1;
    }
    const auto& left = g.nodes_[lo];
    State y{};
    if (left.time == t)
        y = {left.a, left.b, left.c};
    else {
        const auto& right = g.nodes_[lo + 1];
        const double h = right.time - left.time, u = (t - left.time) / h, v = 1 - u;
        if (mode == Interpolation::linear)
            y = {v * left.a + u * right.a, v * left.b + u * right.b, v * left.c + u * right.c};
        else {
            const double a = (1 + 2 * u) * v * v, b = u * v * v * h, c = u * u * (3 - 2 * u),
                         d = -u * u * v * h;
            y = {a * left.a + b * left.da + c * right.a + d * right.da,
                 a * left.b + b * left.db + c * right.b + d * right.db,
                 a * left.c + b * left.dc + c * right.c + d * right.dc};
            if (y[0] < 0) {
                y[0] = v * left.a + u * right.a;
                out.linear_fallbacks |= 1U;
            }
            if (y[2] < left.c || y[2] > right.c) {
                y[2] = v * left.c + u * right.c;
                out.linear_fallbacks |= 2U;
            }
        }
    }
    const auto p = parameters(g.curve_[left.segment], g.curve_[left.segment + 1], t);
    if (!finite(y) || y[0] < 0 || y[2] > 0 || !std::isfinite(p.eta) || p.eta <= 0) {
        out.status = Status::infeasible;
        out.reason = Reason::numerical;
        return out;
    }
    out.a = y[0];
    out.b = y[1];
    out.c = y[2];
    out.eta = p.eta;
    out.risk = p.risk;
    out.drift = p.drift;
    out.value = (.5 * y[0] * q + y[1]) * q + y[2];
    out.gradient = y[0] * q + y[1];
    out.unconstrained_sell_rate = out.gradient / (2 * p.eta);
    if (!std::isfinite(out.value) || !std::isfinite(out.gradient) ||
        !std::isfinite(out.unconstrained_sell_rate)) {
        out.status = Status::overflow;
        out.reason = Reason::numerical;
        return out;
    }
    out.lower = static_cast<std::uint32_t>(lo);
    out.at_terminal = t == g.nodes_[g.count_ - 1].time;
    out.sell_only_instantaneous =
        !out.at_terminal && ((q > 0 && out.unconstrained_sell_rate >= 0) ||
                             (q == 0 && out.unconstrained_sell_rate == 0));
    out.status = Status::ok;
    out.reason = Reason::ready;
    return out;
}
} // namespace research::hjb_candidate
