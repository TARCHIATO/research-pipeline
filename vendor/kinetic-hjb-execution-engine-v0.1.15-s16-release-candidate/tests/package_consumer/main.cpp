#include <kinetic_hjb/engine.hpp>
#include <kinetic_hjb/version.hpp>

#include <cstdlib>

int main() {
    static_assert(kinetic_hjb::version::major == 0);
    static_assert(kinetic_hjb::version::minor == 1);
    static_assert(kinetic_hjb::version::patch == 15);
    const kinetic_hjb::EngineConfig config{
        .eta_0 = 1.0,
        .alpha = 0.0,
        .risk_aversion = 0.0,
        .time_horizon_seconds = 1.0,
        .terminal_penalty = 0.01,
        .rho_min = 0.01,
        .eta_min = 0.01,
        .eta_max = 10.0,
    };
    kinetic_hjb::HJBExecutionEngine<> engine(config);
    engine.update_friction(kinetic_hjb::KineticState{
        .rho_lob = 1.0,
        .trace_sigma_lob = 0.0,
        .macro_volatility = 0.0,
        .timestamp_ns = 1,
    });
    return engine.get_optimal_rate(1.0, 0.5) > 0.0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
