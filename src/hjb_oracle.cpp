#include "research/hjb_oracle.hpp"
#include "research/detail/twofold.hpp"
#include <algorithm>
#include <array>
#include <cfenv>
#include <cmath>
namespace research::hjb_oracle {
namespace {
using namespace detail;
using State = std::array<DD, 3>;
constexpr unsigned levels = 8;
struct Runner {
    const Request& request;
    Solution out{};
    const Knot *left{}, *right{};
    bool exhausted{};
    DD interpolate(double a, double b, DD time) const noexcept {
        const auto ratio = div(sub(time, {left->time, 0}), sub({right->time, 0}, {left->time, 0}));
        return add({a, 0}, mul(sub({b, 0}, {a, 0}), ratio));
    }
    bool rhs(DD time, const State& y, State& f) noexcept {
        if (out.rhs_evaluations == request.rhs_budget) {
            exhausted = true;
            return false;
        }
        ++out.rhs_evaluations;
        for (auto x : y)
            if (!finite(x))
                return false;
        if (negative(y[0]))
            return false;
        const auto eta = interpolate(left->eta, right->eta, time);
        const auto risk = interpolate(left->risk, right->risk, time);
        const auto mu = interpolate(left->drift, right->drift, time);
        if (negative(eta) || zero(eta) || negative(risk))
            return false;
        const auto inverse = div({1, 0}, mul({2, 0}, eta));
        f = {sub(risk, mul(mul(y[0], y[0]), inverse)), sub(neg(mu), mul(mul(y[0], y[1]), inverse)),
             neg(mul(mul(y[1], y[1]), mul({.5, 0}, inverse)))};
        for (auto x : f)
            if (!finite(x))
                return false;
        return true;
    }
    bool midpoint(DD time, const State& y, DD h, DD endpoint, unsigned n, State& answer) noexcept {
        const auto small = div(h, {static_cast<double>(n), 0});
        State f{};
        if (!rhs(time, y, f))
            return false;
        State previous = y, current{};
        for (unsigned j = 0; j < 3; ++j)
            current[j] = add(y[j], mul(small, f[j]));
        for (unsigned i = 1; i < n; ++i) {
            const auto t = sub(time, mul(small, {static_cast<double>(i), 0}));
            if (!rhs(t, current, f))
                return false;
            State next{};
            for (unsigned j = 0; j < 3; ++j)
                next[j] = add(previous[j], mul(mul({2, 0}, small), f[j]));
            previous = current;
            current = next;
        }
        if (!rhs(endpoint, current, f))
            return false;
        for (unsigned j = 0; j < 3; ++j)
            answer[j] = mul({.5, 0}, add(add(current[j], previous[j]), mul(small, f[j])));
        return true;
    }
    bool attempt(DD time, const State& y, DD h, DD endpoint, State& result,
                 double& error) noexcept {
        std::array<std::array<State, levels>, levels> table{};
        error = INFINITY;
        for (unsigned k = 0; k < levels; ++k) {
            const unsigned n = 2 * (k + 1);
            if (!midpoint(time, y, h, endpoint, n, table[k][0]))
                return false;
            for (unsigned j = 1; j <= k; ++j) {
                const unsigned old = 2 * (k - j + 1);
                const auto factor = div({static_cast<double>(old * old), 0},
                                        {static_cast<double>(n * n - old * old), 0});
                for (unsigned m = 0; m < 3; ++m)
                    table[k][j][m] =
                        add(table[k][j - 1][m],
                            mul(sub(table[k][j - 1][m], table[k - 1][j - 1][m]), factor));
            }
            if (k < 2)
                continue;
            double ratio{};
            for (unsigned j = 0; j < 3; ++j) {
                const auto delta = sub(table[k][k][j], table[k - 1][k - 1][j]);
                const double scale = request.absolute_tolerance +
                                     request.relative_tolerance *
                                         std::max(magnitude(y[j]), magnitude(table[k][k][j]));
                ratio = std::max(ratio, magnitude(delta) / scale);
                if (!finite(table[k][k][j]) || !std::isfinite(ratio))
                    return false;
            }
            error = ratio;
            if (ratio <= 1 && !negative(table[k][k][0]) && !negative(neg(table[k][k][2]))) {
                result = table[k][k];
                return true;
            }
        }
        return false;
    }
};
bool valid(const Request& r) noexcept {
    if (std::fegetround() != FE_TONEAREST)
        return false;
    if (r.knots.size() < 2 || r.knots.size() > knot_capacity || r.knots.front().time != 0)
        return false;
    if (!std::isfinite(r.terminal) || r.terminal < 0 || r.terminal > 1e6 ||
        !std::isfinite(r.query) || r.query < 0 || !std::isfinite(r.inventory) ||
        std::abs(r.inventory) > 1e6)
        return false;
    if (!std::isfinite(r.absolute_tolerance) || r.absolute_tolerance < 1e-28 ||
        r.absolute_tolerance > 1e-6 || !std::isfinite(r.relative_tolerance) ||
        r.relative_tolerance < 1e-28 || r.relative_tolerance > 1e-6 || r.rhs_budget == 0 ||
        r.rhs_budget > 1'000'000)
        return false;
    double previous = -1;
    for (const auto& k : r.knots) {
        if (!std::isfinite(k.time) || k.time < 0 || k.time > 1e4 || k.time <= previous ||
            !std::isfinite(k.eta) || k.eta < 1e-6 || k.eta > 1e6 || !std::isfinite(k.risk) ||
            k.risk < 0 || k.risk > 1e6 || !std::isfinite(k.drift) || std::abs(k.drift) > 1e6)
            return false;
        previous = k.time;
    }
    return r.query <= r.knots.back().time;
}
} // namespace
Solution solve(const Request& request) noexcept {
    if (!valid(request))
        return {Status::invalid, Reason::input};
    Runner runner{request};
    auto& out = runner.out;
    State y{{{request.terminal, 0}, {0, 0}, {0, 0}}};
    DD time{request.knots.back().time, 0};
    for (std::size_t index = request.knots.size() - 1; index > 0; --index) {
        if (!negative(sub({request.query, 0}, time)))
            break;
        runner.left = &request.knots[index - 1];
        runner.right = &request.knots[index];
        const DD target{std::max(request.query, runner.left->time), 0};
        DD step = sub(time, target);
        while (negative(sub(target, time))) {
            const auto remaining = sub(time, target);
            if (negative(sub(remaining, step)))
                step = remaining;
            if (zero(step) || zero(sub(time, sub(time, step)))) {
                out.status = Status::unavailable;
                out.reason = Reason::step_underflow;
                return out;
            }
            State candidate{};
            double error{};
            const auto endpoint = step == remaining ? target : sub(time, step);
            if (runner.attempt(time, y, step, endpoint, candidate, error)) {
                time = endpoint;
                y = candidate;
                ++out.accepted_steps;
                out.last_error_ratio = error;
                out.maximum_accepted_error_ratio =
                    std::max(out.maximum_accepted_error_ratio, error);
                if (error < .01)
                    step = mul(step, {2, 0});
            } else {
                ++out.rejected_steps;
                out.last_error_ratio = error;
                if (runner.exhausted) {
                    out.status = Status::capacity;
                    out.reason = Reason::budget;
                    return out;
                }
                step = mul(step, {.5, 0});
            }
        }
        ++out.segments;
    }
    // At a knot the continuous coefficient has the same left/right value.
    std::size_t i = 1;
    while (i + 1 < request.knots.size() && request.query > request.knots[i].time)
        ++i;
    runner.left = &request.knots[i - 1];
    runner.right = &request.knots[i];
    const auto eta = runner.interpolate(runner.left->eta, runner.right->eta, {request.query, 0});
    out.a = y[0];
    out.b = y[1];
    out.c = y[2];
    const DD q{request.inventory, 0};
    out.gradient = add(mul(y[0], q), y[1]);
    out.value = add(mul(add(mul(mul({.5, 0}, y[0]), q), y[1]), q), y[2]);
    out.unconstrained_sell_rate = div(out.gradient, mul({2, 0}, eta));
    if (!finite(out.value) || !finite(out.gradient) || !finite(out.unconstrained_sell_rate)) {
        out.status = Status::overflow;
        out.reason = Reason::numerical;
        return out;
    }
    out.at_terminal = request.query == request.knots.back().time;
    out.sell_only_instantaneous =
        !out.at_terminal && ((request.inventory > 0 && !negative(out.unconstrained_sell_rate)) ||
                             (request.inventory == 0 && zero(out.unconstrained_sell_rate)));
    out.status = Status::ok;
    out.reason = Reason::complete;
    return out;
}
} // namespace research::hjb_oracle
