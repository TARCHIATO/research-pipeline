#include "FilteredMartingaleReference.h"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>

namespace {

[[nodiscard]] macro_scale_bridge::KineticState make_tick(
    const std::size_t index,
    const std::int64_t timestamp_ns) {
    const double phase = static_cast<double>(index % 251U) / 251.0;
    return macro_scale_bridge::KineticState{
        .mid_price = 100.0 * std::exp(0.00001 * static_cast<double>(index) +
                                     0.0005 * std::sin(phase)),
        .rho_bid = 2.0,
        .rho_ask = 1.0,
        .tr_sigma_lob = 50.0,
        .implied_vol = 0.20,
        .timestamp_ns = timestamp_ns,
    };
}

[[nodiscard]] bool require(const bool condition, const char* const message) {
    if (!condition) {
        std::cerr << "reference engine smoke failure: " << message << '\n';
    }
    return condition;
}

}  // namespace

int main() {
    using macro_scale_bridge::EngineStatus;
    using macro_scale_bridge::kWarmupTicks;
    using macro_scale_bridge::reference::FilteredMartingaleReference;

    FilteredMartingaleReference engine{};
    bool valid = true;
    macro_scale_bridge::MacroSignal signal{};
    constexpr std::int64_t tick_interval_ns = 1'000'000LL;

    for (std::size_t index = 0U; index < kWarmupTicks; ++index) {
        signal = engine.on_tick(make_tick(
            index,
            static_cast<std::int64_t>(index + 1U) * tick_interval_ns));
        if (index + 1U < kWarmupTicks) {
            valid &= require(
                signal.status == EngineStatus::NOT_READY,
                "engine became ready before full warm-up");
        }
    }

    valid &= require(signal.status == EngineStatus::READY, "ready transition");
    valid &= require(std::isfinite(signal.tau_star_ms), "finite tau_star");
    valid &= require(std::isfinite(signal.discrepancy), "finite discrepancy");
    valid &= require(std::isfinite(signal.sigma_realized), "finite volatility");
    valid &= require(engine.history_size() == kWarmupTicks, "history length");

    auto invalid_tick = make_tick(kWarmupTicks, signal.timestamp_ns + tick_interval_ns);
    invalid_tick.mid_price = std::numeric_limits<double>::quiet_NaN();
    const auto accepted_before_reject = engine.diagnostics().accepted_ticks;
    const auto invalid_signal = engine.on_tick(invalid_tick);
    valid &= require(
        invalid_signal.status == EngineStatus::INVALID_INPUT,
        "NaN input rejection");
    valid &= require(
        engine.history_size() == kWarmupTicks,
        "invalid input changed analytical history");
    valid &= require(
        engine.diagnostics().accepted_ticks == accepted_before_reject &&
        engine.diagnostics().rejected_ticks == 1U,
        "invalid input diagnostics");

    const auto gap_tick = make_tick(
        kWarmupTicks + 1U,
        signal.timestamp_ns + 5'000'000'001LL);
    const auto gap_signal = engine.on_tick(gap_tick);
    valid &= require(
        gap_signal.status == EngineStatus::RESET_AFTER_GAP,
        "gap reset status");
    valid &= require(engine.history_size() == 1U, "gap reset history");
    valid &= require(engine.diagnostics().gap_resets == 1U, "gap counter");

    engine.reset_session();
    valid &= require(engine.history_size() == 0U, "session reset history");
    valid &= require(
        engine.diagnostics().session_resets == 1U,
        "session reset diagnostics");

    if (!valid) {
        return EXIT_FAILURE;
    }
    std::cout << "FMD Phase 2 reference engine smoke test: OK\n";
    return EXIT_SUCCESS;
}

