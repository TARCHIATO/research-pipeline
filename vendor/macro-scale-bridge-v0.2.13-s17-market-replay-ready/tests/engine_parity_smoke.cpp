#include "FilteredMartingaleEngine.h"
#include "FilteredMartingaleReference.h"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <memory>

namespace {

[[nodiscard]] bool nearly_equal(
    const double actual,
    const double expected) noexcept {
    constexpr double tolerance = 1.0e-9;
    return std::abs(actual - expected) <=
           tolerance + tolerance * std::abs(expected);
}

[[nodiscard]] bool compare_signal(
    const macro_scale_bridge::MacroSignal& actual,
    const macro_scale_bridge::MacroSignal& expected,
    const std::size_t index) {
    const bool equal =
        actual.timestamp_ns == expected.timestamp_ns &&
        nearly_equal(actual.tau_star_ms, expected.tau_star_ms) &&
        nearly_equal(actual.mu_macro, expected.mu_macro) &&
        nearly_equal(actual.delta_sigma, expected.delta_sigma) &&
        nearly_equal(actual.discrepancy, expected.discrepancy) &&
        nearly_equal(actual.sigma_realized, expected.sigma_realized) &&
        actual.direction == expected.direction &&
        actual.volatility == expected.volatility &&
        actual.status == expected.status;
    if (!equal) {
        std::cerr << "engine/reference mismatch at tick " << index
                  << "\n  D: " << actual.discrepancy << " vs "
                  << expected.discrepancy
                  << "\n  sigma: " << actual.sigma_realized << " vs "
                  << expected.sigma_realized << '\n';
    }
    return equal;
}

}  // namespace

int main() {
    using macro_scale_bridge::FilteredMartingaleEngine;
    using macro_scale_bridge::KineticState;
    using macro_scale_bridge::kWarmupTicks;
    using macro_scale_bridge::reference::FilteredMartingaleReference;

    auto engine = std::make_unique<FilteredMartingaleEngine>();
    FilteredMartingaleReference reference{};

    double log_price = std::log(100.0);
    std::int64_t timestamp_ns{};
    constexpr std::size_t comparison_ticks = 256U;
    const auto total_ticks = kWarmupTicks + comparison_ticks;

    for (std::size_t index = 0U; index < total_ticks; ++index) {
        const double phase = static_cast<double>(index);
        const double volatility_scale =
            ((index / 997U) & 1U) == 0U ? 1.0 : 3.0;
        const double return_value = volatility_scale *
            (0.000015 * std::sin(phase * 0.017) +
             0.000009 * std::cos(phase * 0.041));
        log_price += return_value;
        timestamp_ns += 700'000LL +
            static_cast<std::int64_t>(index % 11U) * 31'337LL;

        const KineticState tick{
            .mid_price = std::exp(log_price),
            .rho_bid = 1.5 + 0.2 * std::sin(phase * 0.013),
            .rho_ask = 1.4 + 0.2 * std::cos(phase * 0.019),
            .tr_sigma_lob = 5.0 + 45.0 *
                (0.5 + 0.5 * std::sin(phase * 0.007)),
            .implied_vol = 0.18 + 0.03 * std::sin(phase * 0.003),
            .timestamp_ns = timestamp_ns,
        };

        const auto actual = engine->on_tick(tick);
        const auto expected = reference.on_tick(tick);
        if (!compare_signal(actual, expected, index)) {
            return EXIT_FAILURE;
        }
    }

    const auto engine_diagnostics = engine->diagnostics();
    const auto reference_diagnostics = reference.diagnostics();
    if (engine_diagnostics.accepted_ticks != reference_diagnostics.accepted_ticks ||
        engine_diagnostics.rejected_ticks != reference_diagnostics.rejected_ticks ||
        engine->history_size() != reference.history_size()) {
        std::cerr << "engine/reference diagnostics mismatch\n";
        return EXIT_FAILURE;
    }

    std::cout << "FMD incremental/reference parity smoke test: OK\n";
    return EXIT_SUCCESS;
}

