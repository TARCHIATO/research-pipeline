#include "research/hjb_comparison.hpp"
#include <algorithm>
#include <cfenv>
#include <cmath>
#include <limits>
namespace research::hjb_comparison {
namespace {
struct Phi {
    double c, s, c2, s3;
};
Phi phi(double lambda2, double t) noexcept {
    const double x2 = lambda2 * t * t;
    double c = 1, s = 1, c2 = .5, s3 = 1. / 6, tc = c, ts = s, tc2 = c2, ts3 = s3;
    for (unsigned j = 1; j < 32; ++j) {
        const double n = 2 * static_cast<double>(j);
        tc *= x2 / ((n - 1) * n);
        ts *= x2 / (n * (n + 1));
        tc2 *= x2 / ((n + 1) * (n + 2));
        ts3 *= x2 / ((n + 2) * (n + 3));
        c += tc;
        s += ts;
        c2 += tc2;
        s3 += ts3;
    }
    return {c, t * s, t * t * c2, t * t * t * s3};
}
bool valid(const Scenario& s) noexcept {
    const std::array values{s.eta,         s.risk,      s.terminal,    s.inventory, s.horizon,
                            s.model_begin, s.model_end, s.truth_begin, s.truth_end, s.target};
    for (double v : values)
        if (!std::isfinite(v))
            return false;
    return std::fegetround() == FE_TONEAREST && s.eta >= .05 && s.eta <= 10 && s.risk >= 0 &&
           s.risk <= 2 && s.terminal >= .05 && s.terminal <= 4 && s.inventory >= 0 &&
           s.inventory <= 10 && s.horizon >= .1 && s.horizon <= 2 && std::abs(s.model_begin) <= 4 &&
           std::abs(s.model_end) <= 4 && std::abs(s.truth_begin) <= 4 &&
           std::abs(s.truth_end) <= 4 && s.target >= 0 && s.target <= s.inventory &&
           s.risk * s.horizon * s.horizon / (2 * s.eta) <= 16;
}
double shoot(const Scenario& s, double mu, double end) noexcept {
    const auto p = phi(s.risk / (2 * s.eta), s.horizon);
    return (s.target - s.inventory * p.c + mu * p.c2 / (2 * s.eta) +
            (end - mu) * p.s3 / (2 * s.eta * s.horizon)) /
           p.s;
}
Point exact(const Scenario& s, double mu, double end, double z, double t) noexcept {
    const double l2 = s.risk / (2 * s.eta), slope = (end - mu) / s.horizon;
    const auto p = phi(l2, t);
    return {
        Status::ok,
        s.inventory * p.c + z * p.s - mu * p.c2 / (2 * s.eta) - slope * p.s3 / (2 * s.eta),
        -(s.inventory * l2 * p.s + z * p.c - mu * p.s / (2 * s.eta) - slope * p.c2 / (2 * s.eta)),
        false};
}
using State = std::array<double, 4>;
State rhs(const Scenario& s, const State& x, double t) noexcept {
    const double l2 = s.risk / (2 * s.eta),
                 mu = s.model_begin + (s.model_end - s.model_begin) * t / s.horizon;
    return {x[1], l2 * x[0] - mu / (2 * s.eta), x[3], l2 * x[2]};
}
State add(const State& x, const State& k, double h) noexcept {
    State out{};
    for (unsigned i = 0; i < 4; ++i)
        out[i] = x[i] + h * k[i];
    return out;
}
} // namespace
double soft_residual(const Scenario& s) noexcept {
    if (!valid(s))
        return std::numeric_limits<double>::quiet_NaN();
    const auto p = phi(s.risk / (2 * s.eta), s.horizon);
    return s.inventory / (p.c + s.terminal * p.s / (2 * s.eta));
}
BuildResult build(Workspace& w, const Request& r) noexcept {
    w.count_ = 0;
    w.result_ = {};
    const auto& s = r.scenario;
    auto& out = w.result_;
    if (!valid(s) || r.exact.size() != r.rk4.size() || r.exact.size() < 2) {
        out.status = Status::invalid;
        return out;
    }
    const auto n = r.exact.size() - 1;
    if (n != 16 && n != 32 && n != 64 && n != 128) {
        out.status = n > 128 ? Status::capacity : Status::unsupported;
        return out;
    }
    std::array<std::array<double, capacity>, 2> copied{};
    for (unsigned k = 0; k < 2; ++k) {
        const auto input = k == 0 ? r.exact : r.rk4;
        for (std::size_t i = 0; i <= n; ++i) {
            if (!std::isfinite(input[i]) || input[i] <= 0 ||
                input[i] > std::max(s.terminal, std::sqrt(2 * s.eta * s.risk)) * (1 + 1e-12)) {
                out.status = Status::invalid;
                return out;
            }
            copied[k][i] = input[i];
        }
    }
    w.scenario_ = s;
    w.native_ = copied;
    const double h = s.horizon / static_cast<double>(n);
    std::array<double, 2> raw{}, scale{};
    for (unsigned k = 0; k < 2; ++k) {
        w.integrals_[k][0] = 0;
        for (std::size_t i = 0; i < n; ++i)
            w.integrals_[k][i + 1] =
                w.integrals_[k][i] + h * (w.native_[k][i] + w.native_[k][i + 1]) / (4 * s.eta);
        raw[k] = s.inventory * std::exp(-w.integrals_[k][n]);
        const double sales = s.inventory - raw[k];
        scale[k] = s.inventory == 0 ? 0 : (s.inventory - s.target) / sales;
        if (!std::isfinite(scale[k]) || scale[k] < 0) {
            out.status = Status::unavailable;
            return out;
        }
    }
    std::array<State, capacity> basis{};
    basis[0] = {s.inventory, 0, 0, 1};
    for (std::size_t i = 0; i < n; ++i) {
        const double t = h * static_cast<double>(i);
        const auto& x = basis[i];
        const auto k1 = rhs(s, x, t), k2 = rhs(s, add(x, k1, h / 2), t + h / 2),
                   k3 = rhs(s, add(x, k2, h / 2), t + h / 2), k4 = rhs(s, add(x, k3, h), t + h);
        for (unsigned j = 0; j < 4; ++j)
            basis[i + 1][j] = x[j] + h * (k1[j] + 2 * k2[j] + 2 * k3[j] + k4[j]) / 6;
    }
    const double z = (s.target - basis[n][0]) / basis[n][2];
    for (std::size_t i = 0; i <= n; ++i)
        w.nodes_[i] = {i == n ? s.horizon : h * static_cast<double>(i),
                       basis[i][0] + z * basis[i][2], basis[i][1] + z * basis[i][3]};
    out.status = Status::ok;
    out.steps = static_cast<std::uint32_t>(n);
    out.rhs = static_cast<std::uint32_t>(4 * n);
    out.exact_raw_terminal = raw[0];
    out.rk4_raw_terminal = raw[1];
    out.exact_scale = scale[0];
    out.rk4_scale = scale[1];
    out.model_shoot = shoot(s, s.model_begin, s.model_end);
    out.truth_shoot = shoot(s, s.truth_begin, s.truth_end);
    out.rk4_shoot = z;
    out.rk4_terminal_error = w.nodes_[n].inventory - s.target;
    if (!std::isfinite(z) || !std::isfinite(out.model_shoot) || !std::isfinite(out.truth_shoot) ||
        std::abs(out.rk4_terminal_error) > 1e-10 * std::max(1., s.inventory)) {
        out.status = Status::overflow;
        return out;
    }
    const std::array<hjb_oracle::Knot, 2> curve{
        {{0, s.eta, s.risk, s.model_begin}, {s.horizon, s.eta, s.risk, s.model_end}}};
    const auto candidate =
        hjb_candidate::build(w.candidate_, {curve, s.terminal, static_cast<std::uint32_t>(n)});
    if (candidate.status != Status::ok) {
        out.status = candidate.status;
        return out;
    }
    using Replay = std::array<double, 3>;
    std::array<Replay, capacity> replay{};
    replay[0] = {s.inventory, 0, 1};
    bool replay_ok = true;
    const auto derivative = [&](const Replay& x, double t) {
        const auto c = hjb_candidate::evaluate(w.candidate_, t, 0);
        if (c.status != Status::ok)
            replay_ok = false;
        if (c.linear_fallbacks)
            ++out.candidate_fallback_queries;
        const double L = c.a / (2 * s.eta);
        return Replay{-L * x[0] - c.b / (2 * s.eta), -L * x[1] - x[2] / (2 * s.eta), L * x[2]};
    };
    const auto advance = [](const Replay& x, const Replay& k, double dt) {
        Replay y{};
        for (unsigned j = 0; j < 3; ++j)
            y[j] = x[j] + dt * k[j];
        return y;
    };
    for (std::size_t i = 0; i < n; ++i) {
        const double t = w.nodes_[i].time;
        const auto& x = replay[i];
        const auto k1 = derivative(x, t), k2 = derivative(advance(x, k1, h / 2), t + h / 2),
                   k3 = derivative(advance(x, k2, h / 2), t + h / 2),
                   k4 = derivative(advance(x, k3, h), w.nodes_[i + 1].time);
        for (unsigned j = 0; j < 3; ++j)
            replay[i + 1][j] = x[j] + h * (k1[j] + 2 * k2[j] + 2 * k3[j] + k4[j]) / 6;
    }
    const double calibration = (s.target - replay[n][0]) / replay[n][1];
    for (std::size_t i = 0; i <= n; ++i) {
        const auto x = derivative(replay[i], w.nodes_[i].time);
        w.candidate_nodes_[i] = {w.nodes_[i].time, replay[i][0] + calibration * replay[i][1],
                                 x[0] + calibration * x[1]};
    }
    out.candidate_rhs = candidate.rhs_evaluations;
    out.candidate_flow_rhs = static_cast<std::uint32_t>(4 * n + n + 1);
    out.candidate_shoot = calibration;
    out.candidate_terminal_error = w.candidate_nodes_[n].inventory - s.target;
    if (!replay_ok || !std::isfinite(calibration) ||
        std::abs(out.candidate_terminal_error) > 1e-10 * std::max(1., s.inventory)) {
        out.status = Status::overflow;
        return out;
    }
    w.count_ = static_cast<std::uint32_t>(n + 1);
    return out;
}
Point sample(const Workspace& w, Method method, double t) noexcept {
    Point out{};
    if (std::fegetround() != FE_TONEAREST) {
        out.status = Status::invalid;
        return out;
    }
    if (!w.ready()) {
        out.status = Status::wrong_state;
        return out;
    }
    const auto& s = w.scenario_;
    const auto& r = w.result_;
    if (!std::isfinite(t) || t < 0) {
        out.status = Status::invalid;
        return out;
    }
    if (t > s.horizon) {
        out.status = Status::stale;
        return out;
    }
    const unsigned m = static_cast<unsigned>(method);
    if (m > 8) {
        out.status = Status::unsupported;
        return out;
    }
    const double h = s.horizon / r.steps;
    const auto i = std::min(static_cast<std::uint32_t>(t / h), r.steps - 1);
    const double u = t - w.nodes_[i].time;
    if (m < 4) {
        const unsigned k = m % 2;
        const double a = w.native_[k][i], slope = (w.native_[k][i + 1] - a) / h,
                     integral = w.integrals_[k][i] + (a * u + .5 * slope * u * u) / (2 * s.eta);
        const double raw = s.inventory * std::exp(-integral),
                     rate = (a + slope * u) * raw / (2 * s.eta),
                     factor = k == 0 ? r.exact_scale : r.rk4_scale;
        out.inventory = m < 2 ? raw : s.inventory + factor * (raw - s.inventory);
        out.rate = m < 2 ? rate : factor * rate;
    } else if (method == Method::twap) {
        out.inventory = s.inventory + (s.target - s.inventory) * t / s.horizon;
        out.rate = (s.inventory - s.target) / s.horizon;
    } else if (method == Method::informed_exact)
        out = exact(s, s.model_begin, s.model_end, r.model_shoot, t);
    else if (method == Method::truth_reference)
        out = exact(s, s.truth_begin, s.truth_end, r.truth_shoot, t);
    else {
        const auto& plan = method == Method::candidate_replay ? w.candidate_nodes_ : w.nodes_;
        const auto& l = plan[i];
        const auto& v = plan[i + 1];
        const double x = u / h, x2 = x * x, x3 = x2 * x;
        out.inventory = (2 * x3 - 3 * x2 + 1) * l.inventory + (x3 - 2 * x2 + x) * h * l.derivative +
                        (-2 * x3 + 3 * x2) * v.inventory + (x3 - x2) * h * v.derivative;
        out.rate = -((6 * x2 - 6 * x) * l.inventory + (3 * x2 - 4 * x + 1) * h * l.derivative +
                     (-6 * x2 + 6 * x) * v.inventory + (3 * x2 - 2 * x) * h * v.derivative) /
                   h;
    }
    out.at_terminal = t == s.horizon;
    if (out.at_terminal)
        out.rate = 0;
    out.status =
        std::isfinite(out.inventory) && std::isfinite(out.rate) ? Status::ok : Status::overflow;
    return out;
}
namespace {
struct Integrals {
    double impact{}, square{}, exposure{}, time{};
};
Integrals integrate(const Workspace& w, Method m, bool high, Metrics* metrics) noexcept {
    constexpr std::array<double, 4> x8{.18343464249564980494, .52553240991632898582,
                                       .79666647741362673959, .96028985649753623168};
    constexpr std::array<double, 4> w8{.36268378337836198297, .31370664587788728734,
                                       .22238103445337447054, .10122853629037625915};
    constexpr std::array<double, 2> x4{.33998104358485626480, .86113631159405257522};
    constexpr std::array<double, 2> w4{.65214515486254614263, .34785484513745385737};
    const auto s = w.scenario();
    const unsigned n = w.result().steps;
    const double h = s.horizon / n;
    Integrals out{};
    for (unsigned i = 0; i < n; ++i)
        for (unsigned j = 0; j < (high ? 4U : 2U); ++j)
            for (double sign : {-1., 1.}) {
                const double t = h *
                                 (static_cast<double>(i) + .5 + sign * .5 * (high ? x8[j] : x4[j])),
                             weight = .5 * h * (high ? w8[j] : w4[j]);
                const auto p = sample(w, m, t);
                if (p.status != Status::ok) {
                    out.impact = std::numeric_limits<double>::quiet_NaN();
                    return out;
                }
                out.impact += weight * p.rate * p.rate;
                out.square += weight * p.inventory * p.inventory;
                out.exposure += weight * p.inventory;
                out.time += weight * t * p.inventory;
                if (metrics) {
                    metrics->minimum_inventory = std::min(metrics->minimum_inventory, p.inventory);
                    metrics->maximum_inventory = std::max(metrics->maximum_inventory, p.inventory);
                    metrics->minimum_rate = std::min(metrics->minimum_rate, p.rate);
                    metrics->maximum_rate = std::max(metrics->maximum_rate, p.rate);
                }
            }
    return out;
}
} // namespace
Metrics measure(const Workspace& w, Method m) noexcept {
    Metrics out{};
    const auto s = w.scenario();
    const auto p = sample(w, m, 0), end = sample(w, m, s.horizon);
    if (p.status != Status::ok) {
        out.status = p.status;
        return out;
    }
    if (end.status != Status::ok) {
        out.status = end.status;
        return out;
    }
    out.minimum_inventory = std::min(p.inventory, end.inventory);
    out.maximum_inventory = std::max(p.inventory, end.inventory);
    out.minimum_rate = std::min(p.rate, end.rate);
    out.maximum_rate = std::max(p.rate, end.rate);
    const auto high = integrate(w, m, true, &out), low = integrate(w, m, false, nullptr);
    const double slope = (s.truth_end - s.truth_begin) / s.horizon;
    out.terminal_inventory = end.inventory;
    out.terminal_error = end.inventory - s.target;
    out.comparable = std::abs(out.terminal_error) <= 1e-10 * std::max(1., s.inventory);
    out.impact = s.eta * high.impact;
    out.inventory_square_time = high.square;
    out.risk = .5 * s.risk * high.square;
    out.exposure = high.exposure;
    out.time_exposure = high.time;
    out.drift = -s.truth_begin * high.exposure - slope * high.time;
    out.terminal = .5 * s.terminal * end.inventory * end.inventory;
    out.objective = out.impact + out.risk + out.drift + out.terminal;
    const double low_cost = s.eta * low.impact + .5 * s.risk * low.square -
                            s.truth_begin * low.exposure - slope * low.time + out.terminal;
    out.quadrature_delta = out.objective - low_cost;
    const double tol = 1e-11 * std::max(1., s.inventory);
    out.sampled_buying = out.minimum_rate < -tol;
    out.sampled_short = out.minimum_inventory < -tol;
    out.sampled_excess_inventory = out.maximum_inventory > s.inventory + tol;
    out.status =
        std::isfinite(out.objective) && std::isfinite(low_cost) ? Status::ok : Status::overflow;
    return out;
}
} // namespace research::hjb_comparison
