#include "ReferenceStatistics.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <vector>

namespace macro_scale_bridge::reference {
namespace {

constexpr double kNanosecondsPerMillisecond = 1'000'000.0;
constexpr double kNanosecondsPerSecond = 1'000'000'000.0;

[[nodiscard]] long double squared_weight(
    const std::size_t aggregation_horizon,
    const std::size_t lag) noexcept {
    const auto horizon = static_cast<long double>(aggregation_horizon);
    const auto distance = static_cast<long double>(aggregation_horizon - lag);
    const auto weight = 2.0L * distance / horizon;
    return weight * weight;
}

[[nodiscard]] long double baseline_tail_variance(
    const std::size_t first_lag,
    const std::size_t last_lag,
    const std::size_t aggregation_horizon,
    const std::size_t sample_size) noexcept {
    if (first_lag > last_lag) {
        return 0.0L;
    }

    long double sum{};
    for (auto lag = first_lag; lag <= last_lag; ++lag) {
        const auto sample = static_cast<long double>(sample_size);
        const long double baseline_delta = lag < sample_size
            ? static_cast<long double>(sample_size - lag) / (sample * sample)
            : 1.0L / sample;
        sum += squared_weight(aggregation_horizon, lag) * baseline_delta;
    }
    return sum;
}

void require_history(
    const std::size_t available,
    const std::size_t required,
    const char* const message) {
    if (available < required) {
        throw std::invalid_argument(message);
    }
}

[[nodiscard]] double heteroskedastic_standard_error_impl(
    const std::span<const double> one_tick_returns,
    const std::size_t aggregation_horizon,
    const std::size_t explicit_lag_cap) {
    if (one_tick_returns.size() < 2U || aggregation_horizon < 2U) {
        throw std::invalid_argument("robust error requires n >= 2 and k >= 2");
    }

    long double sum_of_squares{};
    for (const double value : one_tick_returns) {
        const auto wide_value = static_cast<long double>(value);
        sum_of_squares += wide_value * wide_value;
    }
    if (sum_of_squares <= std::numeric_limits<long double>::epsilon()) {
        return 0.0;
    }

    const auto explicit_last_lag = std::min({
        explicit_lag_cap,
        aggregation_horizon - 1U,
        one_tick_returns.size() - 1U});
    long double theta{};

    for (std::size_t lag = 1U; lag <= explicit_last_lag; ++lag) {
        long double cross_product{};
        for (std::size_t index = lag; index < one_tick_returns.size(); ++index) {
            const auto current =
                static_cast<long double>(one_tick_returns[index]);
            const auto lagged =
                static_cast<long double>(one_tick_returns[index - lag]);
            cross_product += current * current * lagged * lagged;
        }

        const long double delta =
            cross_product / (sum_of_squares * sum_of_squares);
        theta += squared_weight(aggregation_horizon, lag) * delta;
    }

    const auto tail_first_lag = explicit_last_lag + 1U;
    const auto tail_last_lag = aggregation_horizon - 1U;
    theta += baseline_tail_variance(
        tail_first_lag,
        tail_last_lag,
        aggregation_horizon,
        one_tick_returns.size());

    return std::sqrt(static_cast<double>(std::max(theta, 0.0L)));
}

}  // namespace

double adaptive_horizon_ms(
    const double tr_sigma_lob,
    const EngineConfig& config) noexcept {
    const double non_negative_trace = std::max(tr_sigma_lob, 0.0);
    const double unconstrained =
        config.c0 / (non_negative_trace + config.tau_denominator_epsilon);
    return std::clamp(
        unconstrained,
        config.tau_min_ms,
        config.tau_max_ms);
}

std::size_t select_horizon_index(
    const std::span<const std::int64_t> timestamps,
    const std::size_t current_index,
    const double tau_star_ms) {
    require_history(
        timestamps.size(),
        current_index + 1U,
        "current timestamp index is outside the supplied history");
    require_history(
        current_index + 1U,
        kMaximumHorizon + 1U,
        "all configured horizons must be available before selection");

    const double target_ns = tau_star_ms * kNanosecondsPerMillisecond;
    std::size_t best_index{};
    double best_distance = std::numeric_limits<double>::infinity();

    for (std::size_t index = 0U; index < kVarianceHorizons.size(); ++index) {
        const auto horizon = kVarianceHorizons[index];
        const auto elapsed_ns =
            timestamps[current_index] - timestamps[current_index - horizon];
        if (elapsed_ns <= 0) {
            throw std::invalid_argument("timestamps must be strictly increasing");
        }

        const double distance =
            std::abs(static_cast<double>(elapsed_ns) - target_ns);
        if (distance < best_distance) {
            best_distance = distance;
            best_index = index;
        }
    }
    return best_index;
}

double sample_variance(const std::span<const double> values) {
    if (values.size() < 2U) {
        throw std::invalid_argument("sample variance requires two values");
    }

    long double mean{};
    for (const double value : values) {
        mean += static_cast<long double>(value);
    }
    mean /= static_cast<long double>(values.size());

    long double squared_deviations{};
    for (const double value : values) {
        const auto deviation = static_cast<long double>(value) - mean;
        squared_deviations += deviation * deviation;
    }

    return static_cast<double>(
        squared_deviations / static_cast<long double>(values.size() - 1U));
}

double bounded_heteroskedastic_standard_error(
    const std::span<const double> one_tick_returns,
    const std::size_t aggregation_horizon,
    const std::size_t robust_lag_cap) {
    return heteroskedastic_standard_error_impl(
        one_tick_returns,
        aggregation_horizon,
        robust_lag_cap);
}

double full_window_heteroskedastic_standard_error(
    const std::span<const double> one_tick_returns,
    const std::size_t aggregation_horizon) {
    return heteroskedastic_standard_error_impl(
        one_tick_returns,
        aggregation_horizon,
        one_tick_returns.size() - 1U);
}

VarianceRatioResult variance_ratio(
    const std::span<const double> log_prices,
    const std::size_t current_index,
    const std::size_t aggregation_horizon,
    const std::size_t micro_window,
    const double micro_variance_floor) {
    if (aggregation_horizon < 2U || micro_window < 2U ||
        micro_variance_floor <= 0.0) {
        throw std::invalid_argument("invalid variance-ratio parameters");
    }
    require_history(
        log_prices.size(),
        current_index + 1U,
        "current price index is outside the supplied history");
    require_history(
        current_index + 1U,
        aggregation_horizon + micro_window,
        "insufficient history for overlapping returns");

    std::vector<double> unit_returns;
    std::vector<double> aggregate_returns;
    unit_returns.reserve(micro_window);
    aggregate_returns.reserve(micro_window);

    const auto first_index = current_index - micro_window + 1U;
    for (auto index = first_index; index <= current_index; ++index) {
        unit_returns.push_back(log_prices[index] - log_prices[index - 1U]);
        aggregate_returns.push_back(
            log_prices[index] - log_prices[index - aggregation_horizon]);
    }

    const double unit_variance = sample_variance(unit_returns);
    const double aggregate_variance = sample_variance(aggregate_returns);
    const double denominator = static_cast<double>(aggregation_horizon) *
                               std::max(unit_variance, micro_variance_floor);
    const double ratio = aggregate_variance / denominator;
    const double standard_error = bounded_heteroskedastic_standard_error(
        unit_returns,
        aggregation_horizon);
    const double z_star = standard_error > 0.0
                              ? (ratio - 1.0) / standard_error
                              : 0.0;
    return {
        .variance_ratio = ratio,
        .standard_error = standard_error,
        .z_star = z_star,
    };
}

double realized_volatility(
    const std::span<const double> log_prices,
    const std::span<const std::int64_t> timestamps,
    const std::size_t current_index,
    const std::size_t aggregation_horizon,
    const double trading_seconds_per_year) {
    if (aggregation_horizon == 0U || trading_seconds_per_year <= 0.0) {
        throw std::invalid_argument("invalid realized-volatility parameters");
    }
    require_history(log_prices.size(), current_index + 1U, "missing prices");
    require_history(timestamps.size(), current_index + 1U, "missing timestamps");
    require_history(
        current_index + 1U,
        aggregation_horizon + 1U,
        "insufficient realized-volatility history");

    const auto first_index = current_index - aggregation_horizon + 1U;
    long double sum_of_squares{};
    for (auto index = first_index; index <= current_index; ++index) {
        const auto value = static_cast<long double>(
            log_prices[index] - log_prices[index - 1U]);
        sum_of_squares += value * value;
    }

    const auto elapsed_ns =
        timestamps[current_index] -
        timestamps[current_index - aggregation_horizon];
    if (elapsed_ns <= 0) {
        throw std::invalid_argument("timestamps must be strictly increasing");
    }
    const auto elapsed_seconds =
        static_cast<long double>(elapsed_ns) / kNanosecondsPerSecond;
    const auto annualized_variance =
        static_cast<long double>(trading_seconds_per_year) *
        sum_of_squares / elapsed_seconds;
    return std::sqrt(static_cast<double>(annualized_variance));
}

}  // namespace macro_scale_bridge::reference
