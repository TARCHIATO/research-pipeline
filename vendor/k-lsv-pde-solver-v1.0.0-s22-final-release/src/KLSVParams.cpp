#include "klsv/KLSVParams.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace klsv {
namespace {

void require_finite(const double value, const char* name) {
    if (!std::isfinite(value)) {
        throw std::invalid_argument{name};
    }
}

} // namespace

void KLSVParams::validate() const {
    const auto& f = financial;
    const auto& v = variance;
    const auto& l = liquidity;

    require_finite(f.spot, "spot must be finite");
    require_finite(f.strike, "strike must be finite");
    require_finite(f.maturity, "maturity must be finite");
    require_finite(f.rate, "rate must be finite");
    require_finite(v.initial_variance, "initial variance must be finite");
    require_finite(v.mean_reversion, "mean reversion must be finite");
    require_finite(v.long_run_variance, "long-run variance must be finite");
    require_finite(v.vol_of_vol, "vol-of-vol must be finite");
    require_finite(v.correlation, "correlation must be finite");
    require_finite(l.sigma0, "sigma0 must be finite");
    require_finite(l.epsilon, "liquidity epsilon must be finite");
    require_finite(l.half_width, "liquidity half-width must be finite");
    require_finite(l.sigma_min, "sigma_min must be finite");
    require_finite(l.sigma_max, "sigma_max must be finite");
    require_finite(grid.s_max, "S_max must be finite");
    require_finite(grid.v_max, "v_max must be finite");

    if (f.spot <= 0.0 || f.strike <= 0.0 || f.maturity <= 0.0) {
        throw std::invalid_argument{"spot, strike and maturity must be positive"};
    }
    if (v.initial_variance < 0.0 || v.mean_reversion < 0.0 || v.long_run_variance < 0.0 ||
        v.vol_of_vol < 0.0) {
        throw std::invalid_argument{"variance parameters must be non-negative"};
    }
    if (std::abs(v.correlation) > 1.0) {
        throw std::invalid_argument{"correlation must be in [-1, 1]"};
    }
    if (l.sigma0 <= 0.0 || l.epsilon <= 0.0 || l.half_width <= 0.0 || l.sigma_min <= 0.0 ||
        l.sigma_max < l.sigma_min) {
        throw std::invalid_argument{"invalid liquidity parameters"};
    }
    if (grid.s_nodes < 20U || grid.v_nodes < 20U || grid.time_steps < 4U) {
        throw std::invalid_argument{"grid requires at least 20x20 nodes and four time steps"};
    }
    constexpr auto maximum_size = std::numeric_limits<std::size_t>::max();
    if (grid.s_nodes > maximum_size / grid.v_nodes) {
        throw std::invalid_argument{"grid dimensions overflow addressable storage"};
    }
    if (grid.time_steps > (maximum_size - 1U) / 2U) {
        throw std::invalid_argument{"time discretization overflows addressable storage"};
    }
    const std::size_t time_layers = 2U * grid.time_steps + 1U;
    if (grid.s_nodes > maximum_size / time_layers) {
        throw std::invalid_argument{
            "local-volatility table dimensions overflow addressable storage"};
    }
    if (grid.s_max < 0.0 || grid.v_max < 0.0) {
        throw std::invalid_argument{"domain maxima cannot be negative"};
    }
    if (resolved_s_max() <= std::max(f.spot, f.strike)) {
        throw std::invalid_argument{"S_max must exceed spot and strike"};
    }
    if (resolved_v_max() <= std::max(v.initial_variance, v.long_run_variance)) {
        throw std::invalid_argument{"v_max must exceed initial and long-run variance"};
    }
}

double KLSVParams::resolved_s_max() const noexcept {
    return grid.s_max > 0.0 ? grid.s_max : 4.0 * financial.strike;
}

double KLSVParams::resolved_v_max() const noexcept {
    return grid.v_max > 0.0
               ? grid.v_max
               : std::max({1.0, 5.0 * variance.initial_variance, 5.0 * variance.long_run_variance});
}

} // namespace klsv
