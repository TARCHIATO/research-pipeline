#include "kinetic_hjb/engine.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <iostream>

int main() {
    const kinetic_hjb::EngineConfig config{
        .eta_0 = 0.8,
        .alpha = 0.15,
        .risk_aversion = 2.0e-4,
        .time_horizon_seconds = 30.0,
        .terminal_penalty = 0.02,
        .rho_min = 0.05,
        .eta_min = 0.02,
        .eta_max = 50.0,
    };
    using Engine = kinetic_hjb::HJBExecutionEngine<
        64,
        kinetic_hjb::SolverMethod::exact_frozen_coefficients>;
    Engine engine(config);

    constexpr std::size_t ticks = 300;
    constexpr double tick_seconds = 0.01;
    double inventory = 10'000.0;
    double theoretical_executed = 0.0;

    for (std::size_t tick = 0; tick < ticks; ++tick) {
        const double step = static_cast<double>(tick % 20U);
        const kinetic_hjb::KineticState state{
            .rho_lob = 1.0 + step * 0.02,
            .trace_sigma_lob = step * 0.01,
            .macro_volatility = 0.15,
            .timestamp_ns = static_cast<std::uint64_t>(tick + 1U) * UINT64_C(10'000'000),
        };
        const auto update = engine.try_update_friction(state);
        if (update != kinetic_hjb::UpdateResult::published) {
            std::cerr << "update rejected: " << kinetic_hjb::to_string(update) << '\n';
            return EXIT_FAILURE;
        }

        const double elapsed = static_cast<double>(tick) * tick_seconds;
        const auto decision = engine.evaluate_optimal_rate(inventory, elapsed);
        if (decision.status != kinetic_hjb::RateEvaluationStatus::valid) {
            std::cerr << "evaluation failed: " << kinetic_hjb::to_string(decision.status)
                      << '\n';
            return EXIT_FAILURE;
        }
        const double quantity = decision.optimal_rate * tick_seconds;
        inventory -= quantity;
        theoretical_executed += quantity;
    }

    std::cout << std::fixed << std::setprecision(6)
              << "initial_inventory=10000.000000\n"
              << "theoretical_executed=" << theoretical_executed << '\n'
              << "remaining_inventory=" << inventory << '\n';
    return EXIT_SUCCESS;
}

