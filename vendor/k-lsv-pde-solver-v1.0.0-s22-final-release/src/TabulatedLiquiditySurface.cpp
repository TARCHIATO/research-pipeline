#include "klsv/utils/TabulatedLiquiditySurface.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace klsv::utils {
namespace {

void validate_axis(const std::span<const double> nodes, const char* message) {
    if (nodes.size() < 2U) {
        throw std::invalid_argument{message};
    }
    if (!std::isfinite(nodes.front())) {
        throw std::invalid_argument{message};
    }
    for (std::size_t i = 1U; i < nodes.size(); ++i) {
        if (!std::isfinite(nodes[i]) || nodes[i] <= nodes[i - 1U]) {
            throw std::invalid_argument{message};
        }
    }
}

std::size_t lower_interval(const AlignedVector<double>& nodes, const double coordinate) noexcept {
    const auto upper = std::upper_bound(nodes.begin(), nodes.end(), coordinate);
    if (upper == nodes.begin()) {
        return 0U;
    }
    if (upper == nodes.end()) {
        return nodes.size() - 2U;
    }
    return static_cast<std::size_t>(std::distance(nodes.begin(), upper) - 1);
}

} // namespace

TabulatedLiquiditySurface::TabulatedLiquiditySurface(
    const std::span<const double> price_nodes, const std::span<const double> time_nodes,
    const std::span<const double> row_major_density)
    : prices_(price_nodes.begin(), price_nodes.end()), times_(time_nodes.begin(), time_nodes.end()),
      density_(row_major_density.begin(), row_major_density.end()) {
    validate_axis(prices_, "price nodes must be finite and strictly increasing");
    validate_axis(times_, "time nodes must be finite and strictly increasing");
    if (density_.size() != prices_.size() * times_.size()) {
        throw std::invalid_argument{"density table has an invalid shape"};
    }
}

double TabulatedLiquiditySurface::evaluate_density(double price, double time) const noexcept {
    if (!std::isfinite(price) || !std::isfinite(time)) {
        return 0.0;
    }
    price = std::clamp(price, prices_.front(), prices_.back());
    time = std::clamp(time, times_.front(), times_.back());
    const std::size_t p = lower_interval(prices_, price);
    const std::size_t t = lower_interval(times_, time);
    const double px = (price - prices_[p]) / (prices_[p + 1U] - prices_[p]);
    const double tx = (time - times_[t]) / (times_[t + 1U] - times_[t]);
    const double lower = std::lerp(value(t, p), value(t, p + 1U), px);
    const double upper = std::lerp(value(t + 1U, p), value(t + 1U, p + 1U), px);
    return std::lerp(lower, upper, tx);
}

} // namespace klsv::utils
