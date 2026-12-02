#pragma once

#include "klsv/AlignedAllocator.hpp"
#include "klsv/Grid2D.hpp"
#include "klsv/ILiquiditySurface.hpp"
#include "klsv/KLSVParams.hpp"

#include <cstddef>
#include <span>

namespace klsv {

/** Immutable local-volatility multiplier sampled before the PDE time loop. */
class LocalVolatilityTable {
  public:
    /** Samples and sanitizes the local multiplier on every required time layer. */
    LocalVolatilityTable(const AxisGrid& s_axis, std::span<const double> evaluation_times,
                         const LiquidityParams& params, const ILiquiditySurface& surface);

    /** Returns the number of time layers. */
    [[nodiscard]] std::size_t time_size() const noexcept {
        return times_.size();
    }
    /** Returns the number of spot nodes per layer. */
    [[nodiscard]] std::size_t s_size() const noexcept {
        return s_size_;
    }
    /** Returns one calendar sampling time. */
    [[nodiscard]] double time(std::size_t index) const noexcept {
        return times_[index];
    }
    /** Returns the multiplier at a time/spot index. */
    [[nodiscard]] double operator()(std::size_t time_index, std::size_t s_index) const noexcept {
        return sigma_[time_index * s_size_ + s_index];
    }

  private:
    AlignedVector<double> times_;
    AlignedVector<double> sigma_;
    std::size_t s_size_{};
};

} // namespace klsv
