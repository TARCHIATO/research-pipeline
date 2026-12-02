#include "FilteredMartingaleReference.h"

#include "ReferenceStatistics.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace macro_scale_bridge::reference {
namespace {

constexpr std::size_t kReferenceCompactionThreshold = 2U * kWarmupTicks;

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

[[nodiscard]] Direction classify_direction(
    const double mu_macro,
    const bool significant) noexcept {
    if (!significant || mu_macro == 0.0) {
        return Direction::NOISE_REGIME;
    }
    return mu_macro > 0.0 ? Direction::SIGNAL_LONG
                          : Direction::SIGNAL_SHORT;
}

}  // namespace

FilteredMartingaleReference::FilteredMartingaleReference(EngineConfig config)
    : config_(config) {
    if (!valid_config(config_)) {
        throw std::invalid_argument("invalid FilteredMartingaleEngine configuration");
    }
    log_prices_.reserve(kReferenceCompactionThreshold + 1U);
    timestamps_.reserve(kReferenceCompactionThreshold + 1U);
}

MacroSignal FilteredMartingaleReference::on_tick(const KineticState& state) {
    if (!valid_input(state)) {
        ++diagnostics_.rejected_ticks;
        return invalid_signal(state);
    }

    const bool reset_after_gap = !timestamps_.empty() &&
        (static_cast<std::uint64_t>(state.timestamp_ns) -
         static_cast<std::uint64_t>(timestamps_.back())) >
            static_cast<std::uint64_t>(config_.reset_gap_ns);
    if (reset_after_gap) {
        clear_history();
        ++diagnostics_.gap_resets;
        ++diagnostics_.accepted_ticks;
        log_prices_.push_back(std::log(state.mid_price));
        timestamps_.push_back(state.timestamp_ns);
        session_sample_count_ = 1U;
        return not_ready_signal(state, EngineStatus::RESET_AFTER_GAP);
    }

    ++diagnostics_.accepted_ticks;
    compact_history_if_needed();
    log_prices_.push_back(std::log(state.mid_price));
    timestamps_.push_back(state.timestamp_ns);
    ++session_sample_count_;

    if (session_sample_count_ < kWarmupTicks) {
        return not_ready_signal(state, EngineStatus::NOT_READY);
    }

    const auto current_index = log_prices_.size() - 1U;
    const double tau_star_ms = adaptive_horizon_ms(state.tr_sigma_lob, config_);
    const auto horizon_index =
        select_horizon_index(timestamps_, current_index, tau_star_ms);
    const auto horizon = kVarianceHorizons[horizon_index];
    const auto ratio = variance_ratio(
        log_prices_,
        current_index,
        horizon,
        kMicroWindow,
        config_.micro_variance_floor);
    const double discrepancy = ratio.z_star - config_.noise_base;
    const bool significant =
        std::abs(discrepancy) > config_.directional_threshold;
    const double imbalance = state.rho_bid - state.rho_ask;
    const double mu_macro =
        significant ? std::abs(discrepancy) * imbalance : 0.0;

    const double sigma_realized = realized_volatility(
        log_prices_,
        timestamps_,
        current_index,
        horizon,
        config_.trading_seconds_per_year);
    const double delta_sigma = sigma_realized - state.implied_vol;
    const auto volatility = apply_volatility_cooldown(
        classify_volatility(delta_sigma, config_.volatility_threshold));

    return MacroSignal{
        .timestamp_ns = state.timestamp_ns,
        .tau_star_ms = tau_star_ms,
        .mu_macro = mu_macro,
        .delta_sigma = delta_sigma,
        .discrepancy = discrepancy,
        .sigma_realized = sigma_realized,
        .direction = classify_direction(mu_macro, significant),
        .volatility = volatility,
        .status = EngineStatus::READY,
    };
}

void FilteredMartingaleReference::reset_session() noexcept {
    clear_history();
    ++diagnostics_.session_resets;
}

const EngineConfig& FilteredMartingaleReference::config() const noexcept {
    return config_;
}

EngineDiagnostics FilteredMartingaleReference::diagnostics() const noexcept {
    return diagnostics_;
}

std::size_t FilteredMartingaleReference::history_size() const noexcept {
    return static_cast<std::size_t>(
        std::min<std::uint64_t>(session_sample_count_, kHistoryCapacity));
}

bool FilteredMartingaleReference::valid_input(
    const KineticState& state) const noexcept {
    const bool finite_values =
        std::isfinite(state.mid_price) &&
        std::isfinite(state.rho_bid) &&
        std::isfinite(state.rho_ask) &&
        std::isfinite(state.tr_sigma_lob) &&
        std::isfinite(state.implied_vol);
    const bool valid_timestamp =
        timestamps_.empty() || state.timestamp_ns > timestamps_.back();
    return finite_values && state.mid_price > 0.0 &&
           state.implied_vol >= 0.0 && valid_timestamp;
}

MacroSignal FilteredMartingaleReference::invalid_signal(
    const KineticState& state) const noexcept {
    return MacroSignal{
        .timestamp_ns = state.timestamp_ns,
        .direction = Direction::NOISE_REGIME,
        .volatility = VolatilitySignal::NEUTRAL,
        .status = EngineStatus::INVALID_INPUT,
    };
}

MacroSignal FilteredMartingaleReference::not_ready_signal(
    const KineticState& state,
    const EngineStatus status) const noexcept {
    return MacroSignal{
        .timestamp_ns = state.timestamp_ns,
        .tau_star_ms = adaptive_horizon_ms(state.tr_sigma_lob, config_),
        .direction = Direction::NOISE_REGIME,
        .volatility = VolatilitySignal::NEUTRAL,
        .status = status,
    };
}

VolatilitySignal FilteredMartingaleReference::apply_volatility_cooldown(
    const VolatilitySignal candidate) noexcept {
    if (!volatility_initialized_) {
        volatility_initialized_ = true;
        volatility_state_ = candidate;
        cooldown_remaining_ = config_.volatility_cooldown_ticks;
        return volatility_state_;
    }

    if (cooldown_remaining_ > 0U) {
        --cooldown_remaining_;
        return volatility_state_;
    }

    if (candidate != volatility_state_) {
        volatility_state_ = candidate;
        cooldown_remaining_ = config_.volatility_cooldown_ticks;
    }
    return volatility_state_;
}

void FilteredMartingaleReference::clear_history() noexcept {
    log_prices_.clear();
    timestamps_.clear();
    session_sample_count_ = 0U;
    volatility_state_ = VolatilitySignal::NEUTRAL;
    cooldown_remaining_ = 0U;
    volatility_initialized_ = false;
}

void FilteredMartingaleReference::compact_history_if_needed() {
    if (log_prices_.size() < kReferenceCompactionThreshold) {
        return;
    }
    const auto retained_begin =
        log_prices_.begin() + static_cast<std::ptrdiff_t>(kWarmupTicks);
    log_prices_.erase(log_prices_.begin(), retained_begin);
    const auto retained_timestamp_begin =
        timestamps_.begin() + static_cast<std::ptrdiff_t>(kWarmupTicks);
    timestamps_.erase(timestamps_.begin(), retained_timestamp_begin);
}

}  // namespace macro_scale_bridge::reference
