#pragma once

#include "klsv/ILiquiditySurface.hpp"

#include <cmath>
#include <limits>
#include <stdexcept>

namespace klsv::utils {

/** Zero-density baseline used to recover a constant local multiplier. */
class ZeroLiquiditySurface final : public ILiquiditySurface {
  public:
    /** Returns the physical zero-price bound. */
    [[nodiscard]] double min_price() const noexcept override {
        return 0.0;
    }
    /** Returns the largest finite representable bound. */
    [[nodiscard]] double max_price() const noexcept override {
        return std::numeric_limits<double>::max();
    }
    /** Returns zero for every input. */
    [[nodiscard]] double evaluate_density(double, double) const noexcept override {
        return 0.0;
    }
};

/** Smooth synthetic LOB density used by the second demonstration scenario. */
class GaussianLiquiditySurface final : public ILiquiditySurface {
  public:
    /** Builds a bounded, time-modulated Gaussian density. */
    GaussianLiquiditySurface(double center, double width, double amplitude, double minimum_price,
                             double maximum_price)
        : center_(center), inverse_width_(1.0 / width), amplitude_(amplitude),
          minimum_price_(minimum_price), maximum_price_(maximum_price) {
        if (!std::isfinite(center) || !std::isfinite(width) || !std::isfinite(amplitude) ||
            width <= 0.0 || amplitude < 0.0 || !std::isfinite(minimum_price) ||
            !std::isfinite(maximum_price) || minimum_price < 0.0 ||
            maximum_price <= minimum_price) {
            throw std::invalid_argument{"invalid Gaussian liquidity surface"};
        }
    }

    /** Returns the configured lower price bound. */
    [[nodiscard]] double min_price() const noexcept override {
        return minimum_price_;
    }
    /** Returns the configured upper price bound. */
    [[nodiscard]] double max_price() const noexcept override {
        return maximum_price_;
    }
    /** Evaluates the analytic Gaussian density. */
    [[nodiscard]] double evaluate_density(double price, double time) const noexcept override {
        const double standardized = (price - center_) * inverse_width_;
        const double time_modulation = 1.0 + 0.1 * std::cos(6.283185307179586 * time);
        return amplitude_ * time_modulation * std::exp(-0.5 * standardized * standardized);
    }

  private:
    double center_{};
    double inverse_width_{};
    double amplitude_{};
    double minimum_price_{};
    double maximum_price_{};
};

} // namespace klsv::utils
