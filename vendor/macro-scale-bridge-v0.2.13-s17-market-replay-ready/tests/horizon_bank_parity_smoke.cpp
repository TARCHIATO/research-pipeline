#include "FilteredMartingaleEngine.h"
#include "FilteredMartingaleReference.h"
#include "ReferenceStatistics.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <vector>

namespace {

[[nodiscard]] bool nearly_equal(
    const double actual,
    const double expected) noexcept {
    constexpr double tolerance = 1.0e-9;
    return std::abs(actual - expected) <=
           tolerance + tolerance * std::abs(expected);
}

[[nodiscard]] bool equal_signal(
    const macro_scale_bridge::MacroSignal& actual,
    const macro_scale_bridge::MacroSignal& expected) noexcept {
    return actual.timestamp_ns == expected.timestamp_ns &&
           nearly_equal(actual.tau_star_ms, expected.tau_star_ms) &&
           nearly_equal(actual.mu_macro, expected.mu_macro) &&
           nearly_equal(actual.delta_sigma, expected.delta_sigma) &&
           nearly_equal(actual.discrepancy, expected.discrepancy) &&
           nearly_equal(actual.sigma_realized, expected.sigma_realized) &&
           actual.direction == expected.direction &&
           actual.volatility == expected.volatility &&
           actual.status == expected.status;
}

[[nodiscard]] bool exercise_horizon(const std::size_t expected_horizon) {
    namespace msb = macro_scale_bridge;
    namespace reference = macro_scale_bridge::reference;

    constexpr double target_horizon_ns = 100'000'000.0;
    const auto interval_ns = static_cast<std::int64_t>(std::llround(
        target_horizon_ns / static_cast<double>(expected_horizon)));
    if (interval_ns <= 0) {
        return false;
    }

    auto engine = std::make_unique<msb::FilteredMartingaleEngine>();
    reference::FilteredMartingaleReference oracle{};
    std::vector<std::int64_t> timestamps;
    timestamps.reserve(msb::kWarmupTicks);

    double log_price = std::log(100.0);
    std::int64_t timestamp_ns{};
    msb::MacroSignal actual{};
    msb::MacroSignal expected{};
    for (std::size_t index = 0U; index < msb::kWarmupTicks; ++index) {
        const double phase = static_cast<double>(index);
        log_price += 0.000012 * std::sin(phase * 0.019) +
                     0.000006 * std::cos(phase * 0.043);
        timestamp_ns += interval_ns;
        timestamps.push_back(timestamp_ns);
        const msb::KineticState tick{
            .mid_price = std::exp(log_price),
            .rho_bid = 1.3 + 0.1 * std::sin(phase * 0.013),
            .rho_ask = 1.2 + 0.1 * std::cos(phase * 0.017),
            .tr_sigma_lob = 1'000.0,
            .implied_vol = 0.2,
            .timestamp_ns = timestamp_ns,
        };
        actual = engine->on_tick(tick);
        expected = oracle.on_tick(tick);
    }

    const auto selected_index = reference::select_horizon_index(
        timestamps,
        timestamps.size() - 1U,
        actual.tau_star_ms);
    const auto selected_horizon = msb::kVarianceHorizons[selected_index];
    const bool valid = selected_horizon == expected_horizon &&
                       actual.status == msb::EngineStatus::READY &&
                       equal_signal(actual, expected) &&
                       engine->diagnostics().accepted_ticks ==
                           msb::kWarmupTicks;
    if (!valid) {
        std::cerr << "horizon-bank parity failure: expected k="
                  << expected_horizon << ", selected k=" << selected_horizon
                  << ", D=" << actual.discrepancy << " vs "
                  << expected.discrepancy << '\n';
    }
    return valid;
}

}  // namespace

int main() {
    for (const auto horizon : macro_scale_bridge::kVarianceHorizons) {
        if (!exercise_horizon(horizon)) {
            return EXIT_FAILURE;
        }
    }

    std::cout << "FMD all-horizon engine/reference parity smoke test: OK\n";
    return EXIT_SUCCESS;
}
