#pragma once

#include "FilteredMartingaleEngine.h"

#include <cstddef>
#include <cstdint>
#include <span>

namespace macro_scale_bridge::reference {

struct VarianceRatioResult final {
    double variance_ratio{1.0};
    double standard_error{};
    double z_star{};
};

[[nodiscard]] double adaptive_horizon_ms(
    double tr_sigma_lob,
    const EngineConfig& config = {}) noexcept;

[[nodiscard]] std::size_t select_horizon_index(
    std::span<const std::int64_t> timestamps,
    std::size_t current_index,
    double tau_star_ms);

[[nodiscard]] double sample_variance(std::span<const double> values);

[[nodiscard]] double bounded_heteroskedastic_standard_error(
    std::span<const double> one_tick_returns,
    std::size_t aggregation_horizon,
    std::size_t robust_lag_cap = kRobustLagCap);

[[nodiscard]] double full_window_heteroskedastic_standard_error(
    std::span<const double> one_tick_returns,
    std::size_t aggregation_horizon);

[[nodiscard]] VarianceRatioResult variance_ratio(
    std::span<const double> log_prices,
    std::size_t current_index,
    std::size_t aggregation_horizon,
    std::size_t micro_window = kMicroWindow,
    double micro_variance_floor = 1.0e-12);

[[nodiscard]] double realized_volatility(
    std::span<const double> log_prices,
    std::span<const std::int64_t> timestamps,
    std::size_t current_index,
    std::size_t aggregation_horizon,
    double trading_seconds_per_year = 5896800.0);

}  // namespace macro_scale_bridge::reference
