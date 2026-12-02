#include "FilteredMartingaleEngine.h"
#include "FilteredMartingaleReference.h"

#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <memory>

namespace {

using macro_scale_bridge::Direction;
using macro_scale_bridge::EngineStatus;
using macro_scale_bridge::FilteredMartingaleEngine;
using macro_scale_bridge::KineticState;
using macro_scale_bridge::VolatilitySignal;
using macro_scale_bridge::reference::FilteredMartingaleReference;

[[nodiscard]] KineticState valid_tick(const std::int64_t timestamp_ns) {
    return KineticState{
        .mid_price = 100.0,
        .rho_bid = 1.1,
        .rho_ask = 1.0,
        .tr_sigma_lob = 20.0,
        .implied_vol = 0.2,
        .timestamp_ns = timestamp_ns,
    };
}

template <typename Engine>
[[nodiscard]] bool invalid_without_history_change(
    Engine& engine,
    const KineticState& tick,
    const char* const label) {
    const auto history_before = engine.history_size();
    const auto accepted_before = engine.diagnostics().accepted_ticks;
    const auto signal = engine.on_tick(tick);
    const bool valid = signal.status == EngineStatus::INVALID_INPUT &&
                       signal.timestamp_ns == tick.timestamp_ns &&
                       signal.direction == Direction::NOISE_REGIME &&
                       signal.volatility == VolatilitySignal::NEUTRAL &&
                       engine.history_size() == history_before &&
                       engine.diagnostics().accepted_ticks == accepted_before;
    if (!valid) {
        std::cerr << "invalid-input boundary failed: " << label << '\n';
    }
    return valid;
}

template <typename Engine>
[[nodiscard]] bool exercise_boundaries(Engine& engine) {
    constexpr std::int64_t first_timestamp = 1'000'000'000LL;
    if (engine.on_tick(valid_tick(first_timestamp)).status !=
        EngineStatus::NOT_READY) {
        return false;
    }

    auto zero_price = valid_tick(first_timestamp + 1LL);
    zero_price.mid_price = 0.0;
    auto negative_price = zero_price;
    negative_price.mid_price = -1.0;
    auto negative_iv = zero_price;
    negative_iv.mid_price = 100.0;
    negative_iv.implied_vol = -0.01;

    bool valid = invalid_without_history_change(
        engine, zero_price, "zero price");
    valid &= invalid_without_history_change(
        engine, negative_price, "negative price");
    valid &= invalid_without_history_change(
        engine, negative_iv, "negative implied volatility");
    valid &= invalid_without_history_change(
        engine, valid_tick(first_timestamp), "duplicate timestamp");
    valid &= invalid_without_history_change(
        engine, valid_tick(first_timestamp - 1LL), "decreasing timestamp");

    const auto exact_gap = valid_tick(first_timestamp + 5'000'000'000LL);
    const auto exact_signal = engine.on_tick(exact_gap);
    valid &= exact_signal.status == EngineStatus::NOT_READY &&
             engine.history_size() == 2U &&
             engine.diagnostics().gap_resets == 0U;

    const auto over_gap = valid_tick(
        exact_gap.timestamp_ns + 5'000'000'001LL);
    const auto reset_signal = engine.on_tick(over_gap);
    valid &= reset_signal.status == EngineStatus::RESET_AFTER_GAP &&
             engine.history_size() == 1U &&
             engine.diagnostics().gap_resets == 1U;

    if (!valid) {
        std::cerr << "gap boundary validation failed\n";
    }
    return valid;
}

template <typename Engine>
[[nodiscard]] bool exercise_extreme_timestamps(Engine& engine) {
    const auto first = engine.on_tick(
        valid_tick(std::numeric_limits<std::int64_t>::min()));
    const auto second = engine.on_tick(
        valid_tick(std::numeric_limits<std::int64_t>::max()));
    return first.status == EngineStatus::NOT_READY &&
           second.status == EngineStatus::RESET_AFTER_GAP &&
           engine.history_size() == 1U;
}

}  // namespace

int main() {
    auto engine = std::make_unique<FilteredMartingaleEngine>();
    FilteredMartingaleReference reference{};
    if (!exercise_boundaries(*engine) || !exercise_boundaries(reference)) {
        return EXIT_FAILURE;
    }

    engine->reset_session();
    reference.reset_session();
    if (!exercise_extreme_timestamps(*engine) ||
        !exercise_extreme_timestamps(reference)) {
        std::cerr << "extreme timestamp gap validation failed\n";
        return EXIT_FAILURE;
    }

    std::cout << "FMD input and timestamp boundary smoke test: OK\n";
    return EXIT_SUCCESS;
}
