#include "kinetic_hjb/engine.hpp"

#include <cstdlib>
#include <iostream>

int main() {
    const kinetic_hjb::EngineConfig config{
        .eta_0 = 1.0,
        .alpha = 0.2,
        .risk_aversion = 1.0e-4,
        .time_horizon_seconds = 300.0,
        .terminal_penalty = 0.01,
        .rho_min = 1.0e-3,
        .eta_min = 1.0e-4,
        .eta_max = 1.0e3,
    };
    kinetic_hjb::HJBExecutionEngine<64> engine(config);

    const kinetic_hjb::KineticState state{
        .rho_lob = 2.0,
        .trace_sigma_lob = 0.1,
        .macro_volatility = 0.2,
        .timestamp_ns = 1,
    };
    if (engine.try_update_friction(state) != kinetic_hjb::UpdateResult::published) {
        std::cerr << "unable to publish the LOB state\n";
        return EXIT_FAILURE;
    }

    const double inventory = 10'000.0;
    const double elapsed_seconds = 25.0;
    const double rate = engine.get_optimal_rate(inventory, elapsed_seconds);
    const auto metadata = engine.current_metadata();

    std::cout << "optimal_rate=" << rate << " units/s\n"
              << "eta_kin=" << metadata.eta_kin << '\n'
              << "generation=" << metadata.generation << '\n';
    return EXIT_SUCCESS;
}

