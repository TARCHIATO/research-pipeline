#include "klsv/LocalVolatilityTable.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace klsv {
namespace {

double clean_density(const ILiquiditySurface& surface, const double price,
                     const double time) noexcept {
    const double bounded_price = std::clamp(price, surface.min_price(), surface.max_price());
    const double density = surface.evaluate_density(bounded_price, time);
    return std::isfinite(density) && density > 0.0 ? density : 0.0;
}

double integrate_density(const AxisGrid& axis, const ILiquiditySurface& surface,
                         const double center, const double time, const double half_width) noexcept {
    const double left = std::max(0.0, center - half_width);
    const double right = std::min(axis[axis.size() - 1U], center + half_width);
    if (right <= left) {
        return 0.0;
    }

    double previous_price = left;
    double previous_density = clean_density(surface, left, time);
    double integral = 0.0;
    const auto first = std::upper_bound(axis.nodes().begin(), axis.nodes().end(), left);
    for (auto iterator = first; iterator != axis.nodes().end() && *iterator < right; ++iterator) {
        const double density = clean_density(surface, *iterator, time);
        integral += 0.5 * (*iterator - previous_price) * (previous_density + density);
        previous_price = *iterator;
        previous_density = density;
    }
    const double right_density = clean_density(surface, right, time);
    integral += 0.5 * (right - previous_price) * (previous_density + right_density);
    return std::max(0.0, integral);
}

} // namespace

LocalVolatilityTable::LocalVolatilityTable(const AxisGrid& s_axis,
                                           const std::span<const double> evaluation_times,
                                           const LiquidityParams& params,
                                           const ILiquiditySurface& surface)
    : times_(evaluation_times.begin(), evaluation_times.end()),
      sigma_(evaluation_times.size() * s_axis.size()), s_size_(s_axis.size()) {
    if (!std::isfinite(params.sigma0) || !std::isfinite(params.epsilon) ||
        !std::isfinite(params.half_width) || !std::isfinite(params.sigma_min) ||
        !std::isfinite(params.sigma_max) || params.sigma0 <= 0.0 || params.epsilon <= 0.0 ||
        params.half_width <= 0.0 || params.sigma_min <= 0.0 ||
        params.sigma_max < params.sigma_min) {
        throw std::invalid_argument{"invalid local-volatility parameters"};
    }
    if (times_.empty() || !std::isfinite(surface.min_price()) ||
        !std::isfinite(surface.max_price()) || surface.min_price() < 0.0 ||
        surface.max_price() <= surface.min_price()) {
        throw std::invalid_argument{"invalid local-volatility sampling domain"};
    }
    for (std::size_t t = 0U; t < times_.size(); ++t) {
        if (!std::isfinite(times_[t]) || times_[t] < 0.0) {
            throw std::invalid_argument{"local-volatility times must be finite and non-negative"};
        }
        for (std::size_t i = 0U; i < s_size_; ++i) {
            const double integral =
                integrate_density(s_axis, surface, s_axis[i], times_[t], params.half_width);
            sigma_[t * s_size_ + i] = std::clamp(params.sigma0 / (params.epsilon + integral),
                                                 params.sigma_min, params.sigma_max);
        }
    }
}

} // namespace klsv
