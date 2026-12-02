#pragma once

#include "klsv/AlignedAllocator.hpp"
#include "klsv/ILiquiditySurface.hpp"

#include <cstddef>
#include <span>

namespace klsv::utils {

/** Immutable price/time density table with bilinear interpolation. */
class TabulatedLiquiditySurface final : public ILiquiditySurface {
  public:
    /** Copies strictly increasing axes and a time-major density table. */
    TabulatedLiquiditySurface(std::span<const double> price_nodes,
                              std::span<const double> time_nodes,
                              std::span<const double> row_major_density);

    /** Returns the first price node. */
    [[nodiscard]] double min_price() const noexcept override {
        return prices_.front();
    }
    /** Returns the last price node. */
    [[nodiscard]] double max_price() const noexcept override {
        return prices_.back();
    }
    /** Evaluates the bilinear interpolant with flat coordinate extrapolation. */
    [[nodiscard]] double evaluate_density(double price, double time) const noexcept override;

    /** Returns the number of price nodes. */
    [[nodiscard]] std::size_t price_size() const noexcept {
        return prices_.size();
    }
    /** Returns the number of time nodes. */
    [[nodiscard]] std::size_t time_size() const noexcept {
        return times_.size();
    }

  private:
    AlignedVector<double> prices_;
    AlignedVector<double> times_;
    AlignedVector<double> density_;

    [[nodiscard]] double value(std::size_t time_index, std::size_t price_index) const noexcept {
        return density_[time_index * prices_.size() + price_index];
    }
};

} // namespace klsv::utils
