#include "research/hjb_domain.hpp"
#include <algorithm>
#include <cfenv>
#include <cmath>
namespace research::hjb_domain {
Assessment assess(const Point& p) noexcept {
    Assessment out{};
    if (p.model_status != Status::ok) {
        out.status = p.model_status;
        return out;
    }
    if (std::fegetround() != FE_TONEAREST || !std::isfinite(p.time) || !std::isfinite(p.horizon) ||
        p.time < 0 || p.horizon < 0 || p.horizon > 1e4 || !std::isfinite(p.inventory) ||
        std::abs(p.inventory) > 1e6 || !std::isfinite(p.eta) || p.eta < 1e-6 || p.eta > 1e6 ||
        !std::isfinite(p.a) || p.a < 0 || p.a > 1e12 || !std::isfinite(p.b) ||
        std::abs(p.b) > 1e12 || !std::isfinite(p.maximum_rate) || p.maximum_rate < 0 ||
        p.maximum_rate > 1e6 || !std::isfinite(p.rate_uncertainty) || p.rate_uncertainty < 0 ||
        p.rate_uncertainty > 1e12) {
        out.status = Status::invalid;
        return out;
    }
    out.rate = (p.a * p.inventory + p.b) / (2 * p.eta);
    out.zero_drift_rate = p.a * p.inventory / (2 * p.eta);
    out.rate_lower = out.rate - p.rate_uncertainty;
    out.rate_upper = out.rate + p.rate_uncertainty;
    if (out.rate_lower > 0)
        out.direction = Direction::sell;
    else if (out.rate_upper < 0)
        out.direction = Direction::buy;
    else if (out.rate == 0 && p.rate_uncertainty == 0)
        out.direction = Direction::hold;
    else {
        out.direction = Direction::uncertain;
        out.incidents |= uncertain_sign;
    }
    if (p.time >= p.horizon) {
        out.incidents |= deadline;
        if (p.inventory != 0)
            out.incidents |= terminal_residual;
    }
    if (p.inventory < 0)
        out.incidents |= short_inventory;
    if (out.rate < 0)
        out.incidents |= buying;
    if (p.inventory == 0 && out.rate > 0)
        out.incidents |= sale_from_flat;
    if (out.rate_upper > p.maximum_rate)
        out.incidents |= rate_capacity;
    if (p.inventory > 0 && out.rate < out.zero_drift_rate)
        out.incidents |= slower_sale;
    if (p.inventory > 0 && out.rate > out.zero_drift_rate)
        out.incidents |= faster_sale;
    const double remaining = std::max(0.0, p.horizon - p.time);
    out.remaining_capacity = p.maximum_rate * remaining;
    if (remaining > 0 && p.inventory >= 0)
        out.required_average = p.inventory / remaining;
    out.completion_possible_under_constant_capacity =
        p.inventory >= 0 && p.inventory <= out.remaining_capacity;
    if (!out.completion_possible_under_constant_capacity)
        out.incidents |= horizon_capacity;
    out.sell_only_compatible =
        p.time < p.horizon && out.rate_lower >= 0 && out.rate_upper <= p.maximum_rate &&
        ((p.inventory > 0) || (p.inventory == 0 && out.rate == 0 && p.rate_uncertainty == 0));
    out.status = std::isfinite(out.required_average) ? Status::ok : Status::overflow;
    return out;
}
Boundary constant_buy_boundary(informed_hjb::Parameters p, double t, double q) noexcept {
    Boundary out{};
    if (!std::isfinite(q) || std::abs(q) > 1e6) {
        out.status = Status::invalid;
        return out;
    }
    p.drift = 1;
    const auto c = informed_hjb::solve(p, t);
    out.status = c.status;
    if (c.status != Status::ok)
        return out;
    out.a = c.a;
    if (t == 0)
        return out;
    const double response = -c.b;
    if (response <= 0 || !std::isfinite(response)) {
        out.status = Status::unavailable;
        return out;
    }
    out.critical_drift = c.a * q / response;
    out.rate_sensitivity = response / (2 * p.eta);
    if (!std::isfinite(out.critical_drift) || !std::isfinite(out.rate_sensitivity)) {
        out.status = Status::overflow;
        return out;
    }
    out.defined = true;
    out.within_drift_domain = std::abs(out.critical_drift) <= 1e12;
    return out;
}
namespace {
bool valid(const Scenario& s) noexcept {
    return std::fegetround() == FE_TONEAREST && std::isfinite(s.eta) && s.eta >= 1e-6 &&
           s.eta <= 1e6 && std::isfinite(s.terminal) && s.terminal >= 0 && s.terminal <= 1e6 &&
           std::isfinite(s.drift) && std::abs(s.drift) <= 1e6 && std::isfinite(s.inventory) &&
           s.inventory >= 0 && s.inventory <= 1e6 && std::isfinite(s.horizon) && s.horizon >= 0 &&
           s.horizon <= 1e4 && (s.horizon == 0 || s.horizon >= 1e-9);
}
Policy finish(Policy p) noexcept {
    const auto& s = p.scenario;
    const double l = p.duration, v = p.initial_rate, a = p.acceleration;
    if (l > 0 && p.end <= p.start) {
        p.status = Status::unavailable;
        return p;
    }
    p.mass_residual = s.inventory - v * l - .5 * a * l * l - p.remaining;
    p.peak_rate = std::max(v, v + a * l);
    p.exposure = s.inventory * p.start + s.inventory * l - v * l * l / 2 - a * l * l * l / 6 +
                 p.remaining * (s.horizon - p.end);
    p.impact = s.eta * (v * v * l + v * a * l * l + a * a * l * l * l / 3);
    p.drift_cost = -s.drift * p.exposure;
    p.terminal_cost = .5 * s.terminal * p.remaining * p.remaining;
    p.objective = p.impact + p.drift_cost + p.terminal_cost;
    if (!std::isfinite(p.objective) || !std::isfinite(p.exposure) ||
        !std::isfinite(p.mass_residual) || p.remaining < 0 || p.remaining > s.inventory || v < 0 ||
        p.peak_rate < 0 || std::abs(p.mass_residual) > 1e-10 * std::max(1.0, s.inventory)) {
        p.status = Status::overflow;
        return p;
    }
    p.completed = p.remaining == 0;
    p.optimal_for_declared_problem = p.mandate != Mandate::projected_zero_terminal;
    p.status = Status::ok;
    return p;
}
} // namespace
Policy sell_only_reference(const Scenario& s, Mandate mandate) noexcept {
    Policy p{};
    p.scenario = s;
    p.mandate = mandate;
    if (!valid(s) || (mandate != Mandate::soft_terminal && mandate != Mandate::hard_completion)) {
        p.status = Status::invalid;
        return p;
    }
    const double q = s.inventory, t = s.horizon, mu = s.drift, eta = s.eta, k = s.terminal;
    if (q == 0)
        return finish(p);
    if (t == 0) {
        if (mandate == Mandate::hard_completion) {
            p.status = Status::infeasible;
            return p;
        }
        p.remaining = q;
        return finish(p);
    }
    if (mandate == Mandate::hard_completion) {
        if (mu == 0) {
            p.duration = t;
            p.initial_rate = q / t;
        } else {
            const double m = std::abs(mu),
                         critical = 2 * std::sqrt(eta) * std::sqrt(q) / std::sqrt(m);
            p.acceleration = mu / (2 * eta);
            p.duration = std::min(t, critical);
            if (mu > 0) {
                p.start = t - p.duration;
                p.initial_rate = critical < t ? 0 : q / t - mu * t / (4 * eta);
            } else
                p.initial_rate = critical < t ? std::sqrt(m) * std::sqrt(q) / std::sqrt(eta)
                                              : q / t - mu * t / (4 * eta);
        }
        p.end = p.start + p.duration;
        p.remaining = 0;
        return finish(p);
    }
    if (mu >= 0 && k == 0) {
        p.remaining = q;
        return finish(p);
    }
    if (mu < 0) {
        const double critical = 2 * std::sqrt(eta) * std::sqrt(q) / std::sqrt(-mu);
        if (critical <= t) {
            p.duration = p.end = critical;
            p.initial_rate = std::sqrt(-mu) * std::sqrt(q) / std::sqrt(eta);
            p.acceleration = mu / (2 * eta);
            return finish(p);
        }
    }
    const double initial = (k * q - mu * t - k * mu * t * t / (4 * eta)) / (2 * eta + k * t);
    p.acceleration = mu / (2 * eta);
    if (initial >= 0) {
        p.duration = p.end = t;
        p.initial_rate = initial;
        p.remaining = (2 * eta * q + .5 * mu * t * t) / (2 * eta + k * t);
    } else {
        const double discriminant = std::sqrt(mu * mu + k * k * mu * q / eta);
        p.duration = 2 * k * q / (mu + discriminant);
        p.start = t - p.duration;
        p.end = t;
        p.remaining = mu * p.duration / k;
    }
    return finish(p);
}
Policy projected_zero_terminal(const Scenario& s) noexcept {
    Policy p{};
    p.scenario = s;
    p.mandate = Mandate::projected_zero_terminal;
    if (!valid(s) || s.terminal != 0) {
        p.status = Status::invalid;
        return p;
    }
    const double q = s.inventory, t = s.horizon, eta = s.eta;
    if (q == 0)
        return finish(p);
    if (t == 0 || s.drift >= 0) {
        p.remaining = q;
        return finish(p);
    }
    const double m = -s.drift, possible = m * t * t / (4 * eta);
    p.initial_rate = m * t / (2 * eta);
    p.acceleration = -m / (2 * eta);
    if (q <= possible) {
        const double d = 4 * eta * q / m;
        p.duration = d / (t + std::sqrt(std::max(0.0, t * t - d)));
        p.remaining = 0;
    } else {
        p.duration = t;
        p.remaining = q - possible;
    }
    p.end = p.duration;
    return finish(p);
}
PathPoint sample(const Policy& p, double t) noexcept {
    PathPoint out{};
    if (std::fegetround() != FE_TONEAREST) {
        out.status = Status::invalid;
        return out;
    }
    if (p.status != Status::ok) {
        out.status = p.status;
        return out;
    }
    if (!std::isfinite(t) || t < 0) {
        out.status = Status::invalid;
        return out;
    }
    if (t > p.scenario.horizon) {
        out.status = Status::stale;
        return out;
    }
    out.at_terminal = t == p.scenario.horizon;
    if (t < p.start)
        out.inventory = p.scenario.inventory;
    else if (t >= p.end)
        out.inventory = p.remaining;
    else {
        const double u = t - p.start;
        out.inventory = p.scenario.inventory - p.initial_rate * u - .5 * p.acceleration * u * u;
        out.rate = p.initial_rate + p.acceleration * u;
    }
    if (out.at_terminal)
        out.rate = 0;
    out.running_cost = p.scenario.eta * out.rate * out.rate - p.scenario.drift * out.inventory;
    out.status = std::isfinite(out.running_cost) && out.inventory >= 0 && out.rate >= 0
                     ? Status::ok
                     : Status::overflow;
    return out;
}
} // namespace research::hjb_domain
