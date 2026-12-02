#include "FilteredMartingaleEngine.h"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <utility>

namespace {

[[nodiscard]] bool require(const bool condition, const char* const message) {
    if (!condition) {
        std::cerr << "engine behavior failure: " << message << '\n';
    }
    return condition;
}

[[nodiscard]] macro_scale_bridge::KineticState next_tick(
    const std::size_t index,
    const std::int64_t timestamp_ns,
    const double implied_vol,
    const double imbalance) {
    const double phase = static_cast<double>(index);
    const double log_price = std::log(100.0) +
        0.0006 * std::sin(phase * 0.021) +
        0.0002 * std::cos(phase * 0.053);
    return macro_scale_bridge::KineticState{
        .mid_price = std::exp(log_price),
        .rho_bid = 2.0 + 0.5 * imbalance,
        .rho_ask = 2.0 - 0.5 * imbalance,
        .tr_sigma_lob = 50.0,
        .implied_vol = implied_vol,
        .timestamp_ns = timestamp_ns,
    };
}

}  // namespace

int main() {
    using macro_scale_bridge::Direction;
    using macro_scale_bridge::EngineConfig;
    using macro_scale_bridge::EngineStatus;
    using macro_scale_bridge::FilteredMartingaleEngine;
    using macro_scale_bridge::VolatilitySignal;
    using macro_scale_bridge::kWarmupTicks;

    static_assert(noexcept(std::declval<FilteredMartingaleEngine&>().on_tick(
        std::declval<const macro_scale_bridge::KineticState&>())));

    bool rejected_bad_config = false;
    try {
        EngineConfig invalid_config{};
        invalid_config.tau_min_ms = -1.0;
        [[maybe_unused]] FilteredMartingaleEngine invalid_engine{invalid_config};
    } catch (const std::invalid_argument&) {
        rejected_bad_config = true;
    }
    bool valid = require(rejected_bad_config, "invalid configuration rejection");

    EngineConfig config{};
    config.directional_threshold = 0.0;
    auto engine = std::make_unique<FilteredMartingaleEngine>(config);

    constexpr std::int64_t interval_ns = 1'000'000LL;
    std::int64_t timestamp_ns{};
    macro_scale_bridge::MacroSignal signal{};
    for (std::size_t index = 0U; index < kWarmupTicks; ++index) {
        timestamp_ns += interval_ns;
        signal = engine->on_tick(next_tick(index, timestamp_ns, 0.0, 1.0));
    }

    valid &= require(signal.status == EngineStatus::READY, "full warm-up");
    valid &= require(
        signal.direction == Direction::SIGNAL_LONG,
        "positive imbalance produces LONG");
    valid &= require(
        signal.volatility == VolatilitySignal::BUY_VOLATILITY,
        "initial realized-volatility purchase");

    timestamp_ns += interval_ns;
    signal = engine->on_tick(next_tick(kWarmupTicks, timestamp_ns, 100.0, -1.0));
    valid &= require(
        signal.direction == Direction::SIGNAL_SHORT,
        "negative imbalance produces SHORT");
    valid &= require(
        signal.volatility == VolatilitySignal::BUY_VOLATILITY,
        "volatility state frozen during cooldown");

    const auto history_before_invalid = engine->history_size();
    auto invalid = next_tick(kWarmupTicks + 1U, timestamp_ns, 100.0, -1.0);
    invalid.rho_bid = std::numeric_limits<double>::infinity();
    const auto invalid_signal = engine->on_tick(invalid);
    valid &= require(
        invalid_signal.status == EngineStatus::INVALID_INPUT,
        "non-finite input rejection");
    valid &= require(
        engine->history_size() == history_before_invalid,
        "rejected tick preserved analytical state");

    for (std::size_t cooldown_tick = 1U; cooldown_tick < 10U; ++cooldown_tick) {
        timestamp_ns += interval_ns;
        signal = engine->on_tick(next_tick(
            kWarmupTicks + cooldown_tick,
            timestamp_ns,
            100.0,
            -1.0));
        valid &= require(
            signal.volatility == VolatilitySignal::BUY_VOLATILITY,
            "cooldown ended too early");
    }

    timestamp_ns += interval_ns;
    signal = engine->on_tick(next_tick(
        kWarmupTicks + 10U,
        timestamp_ns,
        100.0,
        -1.0));
    valid &= require(
        signal.volatility == VolatilitySignal::SELL_VOLATILITY,
        "volatility transition after ten valid ticks");

    timestamp_ns += config.reset_gap_ns + 1LL;
    const auto gap_signal = engine->on_tick(next_tick(
        kWarmupTicks + 11U,
        timestamp_ns,
        0.2,
        1.0));
    valid &= require(
        gap_signal.status == EngineStatus::RESET_AFTER_GAP,
        "gap reset status");
    valid &= require(engine->history_size() == 1U, "gap reset history");
    valid &= require(engine->diagnostics().gap_resets == 1U, "gap reset counter");

    engine->reset_session();
    valid &= require(engine->history_size() == 0U, "explicit session reset");
    valid &= require(
        engine->diagnostics().session_resets == 1U,
        "session reset counter");

    if (!valid) {
        return EXIT_FAILURE;
    }
    std::cout << "FMD production engine behavior smoke test: OK\n";
    return EXIT_SUCCESS;
}
