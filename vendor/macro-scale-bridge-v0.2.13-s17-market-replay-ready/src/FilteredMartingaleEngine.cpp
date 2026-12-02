#include "FilteredMartingaleEngine.h"

#if defined(__FAST_MATH__)
#error "macro_scale_bridge requires strict IEEE-754 semantics; fast-math is forbidden"
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace macro_scale_bridge {
namespace {

constexpr double kNanosecondsPerMillisecond = 1'000'000.0;
constexpr double kNanosecondsPerSecond = 1'000'000'000.0;
constexpr std::size_t kMicroRingCapacity = 128U;
static_assert(std::numeric_limits<double>::is_iec559);
static_assert(is_power_of_two(kMicroRingCapacity));
static_assert(kMicroRingCapacity > kMicroWindow);

[[nodiscard]] bool valid_config(const EngineConfig& config) noexcept {
    return std::isfinite(config.c0) && config.c0 > 0.0 &&
           std::isfinite(config.tau_min_ms) && config.tau_min_ms > 0.0 &&
           std::isfinite(config.tau_max_ms) &&
           config.tau_max_ms >= config.tau_min_ms &&
           std::isfinite(config.tau_denominator_epsilon) &&
           config.tau_denominator_epsilon > 0.0 &&
           std::isfinite(config.micro_variance_floor) &&
           config.micro_variance_floor > 0.0 &&
           std::isfinite(config.noise_base) &&
           std::isfinite(config.directional_threshold) &&
           config.directional_threshold >= 0.0 &&
           std::isfinite(config.volatility_threshold) &&
           config.volatility_threshold >= 0.0 &&
           std::isfinite(config.trading_seconds_per_year) &&
           config.trading_seconds_per_year > 0.0 &&
           config.reset_gap_ns > 0;
}

[[nodiscard]] EngineConfig validated_config(EngineConfig config) {
    if (!valid_config(config)) {
        throw std::invalid_argument(
            "invalid FilteredMartingaleEngine configuration");
    }
    return config;
}

[[nodiscard]] constexpr double squared_weight(
    const std::size_t horizon,
    const std::size_t lag) noexcept {
    const double weight = 2.0 * static_cast<double>(horizon - lag) /
                          static_cast<double>(horizon);
    return weight * weight;
}

[[nodiscard]] double stable_variance(
    const double sum,
    const double sum_of_squares,
    const double count) noexcept {
    const double numerator =
        std::max(sum_of_squares - (sum * sum / count), 0.0);
    return numerator / (count - 1.0);
}

[[nodiscard]] VolatilitySignal classify_volatility(
    const double delta_sigma,
    const double threshold) noexcept {
    if (delta_sigma > threshold) {
        return VolatilitySignal::BUY_VOLATILITY;
    }
    if (delta_sigma < -threshold) {
        return VolatilitySignal::SELL_VOLATILITY;
    }
    return VolatilitySignal::NEUTRAL;
}

[[nodiscard]] Direction classify_direction(const double mu_macro) noexcept {
    if (mu_macro > 0.0) {
        return Direction::SIGNAL_LONG;
    }
    if (mu_macro < 0.0) {
        return Direction::SIGNAL_SHORT;
    }
    return Direction::NOISE_REGIME;
}

}  // namespace

struct alignas(kCacheLineBytes) FilteredMartingaleEngine::Storage final {
    struct HorizonState final {
        double sum{};
        double sum_of_squares{};
    };

    std::array<double, kHistoryCapacity> log_prices;
    std::array<std::int64_t, kHistoryCapacity> timestamps;
    std::array<double, kHistoryCapacity> squared_return_prefix;
    std::array<double, kMicroRingCapacity> recent_returns{};
    std::array<double, kMicroRingCapacity> recent_squared_returns{};
    std::array<HorizonState, kVarianceHorizons.size()> horizons{};
    std::array<double, kRobustLagCap> robust_cross_products{};
    std::array<std::array<double, kRobustLagCap>, kVarianceHorizons.size()>
        robust_weights{};
    std::array<double, kVarianceHorizons.size()> robust_tail_variances{};
    EngineDiagnostics diagnostics{};
    std::uint64_t sample_count{};
    double unit_sum{};
    double unit_sum_of_squares{};
    VolatilitySignal volatility_state{VolatilitySignal::NEUTRAL};
    std::uint32_t cooldown_remaining{};
    bool volatility_initialized{};
};

namespace {

template <typename T, std::size_t Capacity>
[[nodiscard]] T& ring_at(
    std::array<T, Capacity>& ring,
    const std::uint64_t logical_index) noexcept {
    static_assert(is_power_of_two(Capacity));
    return ring[static_cast<std::size_t>(logical_index) & (Capacity - 1U)];
}

template <typename T, std::size_t Capacity>
[[nodiscard]] const T& ring_at(
    const std::array<T, Capacity>& ring,
    const std::uint64_t logical_index) noexcept {
    static_assert(is_power_of_two(Capacity));
    return ring[static_cast<std::size_t>(logical_index) & (Capacity - 1U)];
}

template <typename StorageType>
void clear_analytic_state(StorageType& storage) noexcept {
    storage.horizons = {};
    storage.robust_cross_products = {};
    storage.recent_returns = {};
    storage.recent_squared_returns = {};
    storage.sample_count = 0U;
    storage.unit_sum = 0.0;
    storage.unit_sum_of_squares = 0.0;
    storage.volatility_state = VolatilitySignal::NEUTRAL;
    storage.cooldown_remaining = 0U;
    storage.volatility_initialized = false;
}

[[nodiscard]] double adaptive_horizon_ms(
    const double trace,
    const EngineConfig& config) noexcept {
    return std::clamp(
        config.c0 / (std::max(trace, 0.0) + config.tau_denominator_epsilon),
        config.tau_min_ms,
        config.tau_max_ms);
}

}  // namespace

FilteredMartingaleEngine::FilteredMartingaleEngine(EngineConfig config)
    : config_(validated_config(config)),
      storage_(std::make_unique<Storage>()) {
    static_assert(sizeof(Storage) <= storage_bytes_upper_bound());
    for (std::size_t horizon_index = 0U;
         horizon_index < kVarianceHorizons.size();
         ++horizon_index) {
        const auto horizon = kVarianceHorizons[horizon_index];
        const auto explicit_lags = std::min(kRobustLagCap, horizon - 1U);
        for (std::size_t lag = 1U; lag <= explicit_lags; ++lag) {
            storage_->robust_weights[horizon_index][lag - 1U] =
                squared_weight(horizon, lag);
        }
        double tail_variance{};
        for (std::size_t lag = explicit_lags + 1U; lag < horizon; ++lag) {
            const double baseline_delta = lag < kMicroWindow
                ? static_cast<double>(kMicroWindow - lag) /
                      static_cast<double>(kMicroWindow * kMicroWindow)
                : 1.0 / static_cast<double>(kMicroWindow);
            tail_variance += squared_weight(horizon, lag) * baseline_delta;
        }
        storage_->robust_tail_variances[horizon_index] = tail_variance;
    }
}

FilteredMartingaleEngine::~FilteredMartingaleEngine() noexcept = default;

MacroSignal FilteredMartingaleEngine::on_tick(
    const KineticState& state) noexcept {
    auto& storage = *storage_;
    const bool finite_values =
        std::isfinite(state.mid_price) && std::isfinite(state.rho_bid) &&
        std::isfinite(state.rho_ask) && std::isfinite(state.tr_sigma_lob) &&
        std::isfinite(state.implied_vol);
    const bool valid_timestamp =
        storage.sample_count == 0U ||
        state.timestamp_ns > ring_at(
            storage.timestamps,
            storage.sample_count - 1U);
    if (!finite_values || state.mid_price <= 0.0 || state.implied_vol < 0.0 ||
        !valid_timestamp) {
        ++storage.diagnostics.rejected_ticks;
        return MacroSignal{
            .timestamp_ns = state.timestamp_ns,
            .status = EngineStatus::INVALID_INPUT,
        };
    }

    if (storage.sample_count > 0U) {
        const auto previous_timestamp = ring_at(
            storage.timestamps,
            storage.sample_count - 1U);
        const auto gap_ns = static_cast<std::uint64_t>(state.timestamp_ns) -
                            static_cast<std::uint64_t>(previous_timestamp);
        if (gap_ns > static_cast<std::uint64_t>(config_.reset_gap_ns)) {
            clear_analytic_state(storage);
            ++storage.diagnostics.gap_resets;
            ++storage.diagnostics.accepted_ticks;
            ring_at(storage.log_prices, 0U) = std::log(state.mid_price);
            ring_at(storage.timestamps, 0U) = state.timestamp_ns;
            ring_at(storage.squared_return_prefix, 0U) = 0.0;
            storage.sample_count = 1U;
            return MacroSignal{
                .timestamp_ns = state.timestamp_ns,
                .tau_star_ms = adaptive_horizon_ms(state.tr_sigma_lob, config_),
                .status = EngineStatus::RESET_AFTER_GAP,
            };
        }
    }

    const auto current = storage.sample_count;
    const double log_price = std::log(state.mid_price);
    ring_at(storage.log_prices, current) = log_price;
    ring_at(storage.timestamps, current) = state.timestamp_ns;

    if (current == 0U) {
        ring_at(storage.squared_return_prefix, current) = 0.0;
        ring_at(storage.recent_returns, current) = 0.0;
        ring_at(storage.recent_squared_returns, current) = 0.0;
    } else {
        const double unit_return =
            log_price - ring_at(storage.log_prices, current - 1U);
        const double squared_return = unit_return * unit_return;
        ring_at(storage.recent_returns, current) = unit_return;
        ring_at(storage.recent_squared_returns, current) = squared_return;
        ring_at(storage.squared_return_prefix, current) =
            ring_at(storage.squared_return_prefix, current - 1U) + squared_return;

        if (current > kMicroWindow) {
            const double outgoing = ring_at(
                storage.recent_returns,
                current - kMicroWindow);
            storage.unit_sum -= outgoing;
            storage.unit_sum_of_squares -= ring_at(
                storage.recent_squared_returns,
                current - kMicroWindow);
        }
        storage.unit_sum += unit_return;
        storage.unit_sum_of_squares += squared_return;

        for (std::size_t lag = 1U; lag <= kRobustLagCap; ++lag) {
            if (current > lag) {
                const double lagged_squared = ring_at(
                    storage.recent_squared_returns,
                    current - lag);
                storage.robust_cross_products[lag - 1U] +=
                    squared_return * lagged_squared;
            }
            if (current > kMicroWindow) {
                const auto outgoing_index = current - kMicroWindow;
                const double outgoing_squared = ring_at(
                    storage.recent_squared_returns,
                    outgoing_index);
                const double outgoing_pair_squared = ring_at(
                    storage.recent_squared_returns,
                    outgoing_index + lag);
                storage.robust_cross_products[lag - 1U] -=
                    outgoing_squared * outgoing_pair_squared;
            }
        }

        for (std::size_t horizon_index = 0U;
             horizon_index < kVarianceHorizons.size();
             ++horizon_index) {
            const auto horizon = kVarianceHorizons[horizon_index];
            if (current < horizon) {
                continue;
            }
            const double aggregate_return =
                log_price - ring_at(storage.log_prices, current - horizon);
            auto& horizon_state = storage.horizons[horizon_index];
            if (current >= horizon + kMicroWindow) {
                const auto outgoing_index = current - kMicroWindow;
                const double outgoing =
                    ring_at(storage.log_prices, outgoing_index) -
                    ring_at(storage.log_prices, outgoing_index - horizon);
                horizon_state.sum -= outgoing;
                horizon_state.sum_of_squares -= outgoing * outgoing;
            }
            horizon_state.sum += aggregate_return;
            horizon_state.sum_of_squares += aggregate_return * aggregate_return;
        }
    }

    ++storage.sample_count;
    ++storage.diagnostics.accepted_ticks;
    const double tau_star_ms = adaptive_horizon_ms(state.tr_sigma_lob, config_);
    if (storage.sample_count < kWarmupTicks) {
        return MacroSignal{
            .timestamp_ns = state.timestamp_ns,
            .tau_star_ms = tau_star_ms,
            .status = EngineStatus::NOT_READY,
        };
    }

    std::size_t selected_index{};
    double nearest_distance = std::numeric_limits<double>::infinity();
    for (std::size_t index = 0U; index < kVarianceHorizons.size(); ++index) {
        const auto horizon = kVarianceHorizons[index];
        const auto elapsed_ns = state.timestamp_ns -
            ring_at(storage.timestamps, current - horizon);
        const double distance = std::abs(
            static_cast<double>(elapsed_ns) -
            tau_star_ms * kNanosecondsPerMillisecond);
        if (distance < nearest_distance) {
            nearest_distance = distance;
            selected_index = index;
        }
    }

    const auto horizon = kVarianceHorizons[selected_index];
    const auto& horizon_state = storage.horizons[selected_index];
    constexpr double sample_count = static_cast<double>(kMicroWindow);
    const double unit_variance = stable_variance(
        storage.unit_sum,
        storage.unit_sum_of_squares,
        sample_count);
    const double aggregate_variance = stable_variance(
        horizon_state.sum,
        horizon_state.sum_of_squares,
        sample_count);
    const double variance_ratio = aggregate_variance /
        (static_cast<double>(horizon) *
         std::max(unit_variance, config_.micro_variance_floor));

    double theta = storage.robust_tail_variances[selected_index];
    const double squared_sum =
        storage.unit_sum_of_squares * storage.unit_sum_of_squares;
    if (squared_sum > std::numeric_limits<double>::min()) {
        for (std::size_t lag = 0U; lag < kRobustLagCap; ++lag) {
            theta += storage.robust_weights[selected_index][lag] *
                     storage.robust_cross_products[lag] / squared_sum;
        }
    }
    const double standard_error = std::sqrt(std::max(theta, 0.0));
    const double z_star = standard_error > 0.0
                              ? (variance_ratio - 1.0) / standard_error
                              : 0.0;
    const double discrepancy = z_star - config_.noise_base;
    const bool significant =
        std::abs(discrepancy) > config_.directional_threshold;
    const double mu_macro = significant
        ? std::abs(discrepancy) * (state.rho_bid - state.rho_ask)
        : 0.0;

    const double squared_returns =
        ring_at(storage.squared_return_prefix, current) -
        ring_at(storage.squared_return_prefix, current - horizon);
    const auto elapsed_ns = state.timestamp_ns -
        ring_at(storage.timestamps, current - horizon);
    const double elapsed_seconds =
        static_cast<double>(elapsed_ns) / kNanosecondsPerSecond;
    const double sigma_realized = std::sqrt(
        config_.trading_seconds_per_year * squared_returns / elapsed_seconds);
    const double delta_sigma = sigma_realized - state.implied_vol;
    const auto candidate = classify_volatility(
        delta_sigma,
        config_.volatility_threshold);
    if (!storage.volatility_initialized) {
        storage.volatility_initialized = true;
        storage.volatility_state = candidate;
        storage.cooldown_remaining = config_.volatility_cooldown_ticks;
    } else if (storage.cooldown_remaining > 0U) {
        --storage.cooldown_remaining;
    } else if (candidate != storage.volatility_state) {
        storage.volatility_state = candidate;
        storage.cooldown_remaining = config_.volatility_cooldown_ticks;
    }

    return MacroSignal{
        .timestamp_ns = state.timestamp_ns,
        .tau_star_ms = tau_star_ms,
        .mu_macro = mu_macro,
        .delta_sigma = delta_sigma,
        .discrepancy = discrepancy,
        .sigma_realized = sigma_realized,
        .direction = classify_direction(mu_macro),
        .volatility = storage.volatility_state,
        .status = EngineStatus::READY,
    };
}

void FilteredMartingaleEngine::reset_session() noexcept {
    clear_analytic_state(*storage_);
    ++storage_->diagnostics.session_resets;
}

const EngineConfig& FilteredMartingaleEngine::config() const noexcept {
    return config_;
}

EngineDiagnostics FilteredMartingaleEngine::diagnostics() const noexcept {
    return storage_->diagnostics;
}

std::size_t FilteredMartingaleEngine::history_size() const noexcept {
    return static_cast<std::size_t>(
        std::min<std::uint64_t>(storage_->sample_count, kHistoryCapacity));
}

std::string_view library_version() noexcept {
    return "0.2.13-market-replay-ready";
}

}  // namespace macro_scale_bridge
