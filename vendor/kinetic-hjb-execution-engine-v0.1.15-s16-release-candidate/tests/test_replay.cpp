#include "kinetic_hjb/engine.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string_view>

namespace {

constexpr std::size_t tick_count = 2'000;
constexpr double tick_seconds = 0.005;

int failures = 0;

void expect(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++failures;
    }
}

kinetic_hjb::EngineConfig config() {
    return kinetic_hjb::EngineConfig{
        .eta_0 = 0.8,
        .alpha = 0.15,
        .risk_aversion = 2.0e-4,
        .time_horizon_seconds = 30.0,
        .terminal_penalty = 0.02,
        .rho_min = 0.05,
        .eta_min = 0.02,
        .eta_max = 50.0,
    };
}

kinetic_hjb::KineticState state_for(std::size_t tick) {
    const double density_step = static_cast<double>(tick % 37U);
    const double turbulence_step = static_cast<double>((tick * 7U) % 29U);
    const double volatility_step = static_cast<double>((tick * 11U) % 23U);
    return kinetic_hjb::KineticState{
        .rho_lob = 0.8 + density_step * 0.015,
        .trace_sigma_lob = turbulence_step * 0.01,
        .macro_volatility = 0.12 + volatility_step * 0.002,
        .timestamp_ns = static_cast<std::uint64_t>(tick + 1U) * UINT64_C(5'000'000),
    };
}

std::uint64_t mix(std::uint64_t digest, double value) {
    constexpr std::uint64_t prime = UINT64_C(1099511628211);
    digest ^= std::bit_cast<std::uint64_t>(value);
    return digest * prime;
}

struct ReplayResult final {
    double final_inventory{};
    double cumulative_abs_rate{};
    double maximum_policy_difference{};
    std::uint64_t digest{};
    bool valid{true};
};

ReplayResult run_replay(double initial_inventory) {
    kinetic_hjb::HJBExecutionEngine<64> rk4(config());
    kinetic_hjb::HJBExecutionEngine<
        64,
        kinetic_hjb::SolverMethod::exact_frozen_coefficients>
        exact(config());

    double rk4_inventory = initial_inventory;
    double exact_inventory = initial_inventory;
    double cumulative_abs_rate = 0.0;
    double maximum_policy_difference = 0.0;
    std::uint64_t digest = UINT64_C(1469598103934665603);
    bool valid = true;

    for (std::size_t tick = 0; tick < tick_count; ++tick) {
        const auto state = state_for(tick);
        valid = valid && rk4.try_update_friction(state) == kinetic_hjb::UpdateResult::published;
        valid = valid && exact.try_update_friction(state) == kinetic_hjb::UpdateResult::published;

        const double elapsed = static_cast<double>(tick) * tick_seconds;
        const auto rk4_evaluation = rk4.evaluate_optimal_rate(rk4_inventory, elapsed);
        const auto exact_evaluation = exact.evaluate_optimal_rate(exact_inventory, elapsed);
        valid = valid && rk4_evaluation.status == kinetic_hjb::RateEvaluationStatus::valid;
        valid = valid && exact_evaluation.status == kinetic_hjb::RateEvaluationStatus::valid;
        valid = valid && rk4_evaluation.metadata.timestamp_ns == state.timestamp_ns;
        valid = valid && exact_evaluation.metadata.timestamp_ns == state.timestamp_ns;

        const double denominator = std::max(1.0, std::abs(exact_evaluation.optimal_rate));
        maximum_policy_difference =
            std::max(maximum_policy_difference,
                     std::abs(rk4_evaluation.optimal_rate -
                              exact_evaluation.optimal_rate) /
                         denominator);
        cumulative_abs_rate += std::abs(exact_evaluation.optimal_rate) * tick_seconds;
        digest = mix(digest, exact_evaluation.optimal_rate);
        digest ^= exact_evaluation.metadata.generation;

        rk4_inventory -= rk4_evaluation.optimal_rate * tick_seconds;
        exact_inventory -= exact_evaluation.optimal_rate * tick_seconds;
    }

    valid = valid && std::isfinite(rk4_inventory) && std::isfinite(exact_inventory);
    valid = valid && std::abs(rk4_inventory - exact_inventory) < 1.0e-5;
    return ReplayResult{
        .final_inventory = exact_inventory,
        .cumulative_abs_rate = cumulative_abs_rate,
        .maximum_policy_difference = maximum_policy_difference,
        .digest = digest,
        .valid = valid,
    };
}

void test_deterministic_liquidation_replay() {
    const ReplayResult first = run_replay(10'000.0);
    const ReplayResult second = run_replay(10'000.0);

    expect(first.valid && second.valid, "both deterministic replays remain valid");
    expect(first.digest == second.digest, "decision replay digest is bit-for-bit stable");
    expect(first.final_inventory == second.final_inventory,
           "final inventory is bit-for-bit reproducible");
    expect(first.final_inventory > 0.0 && first.final_inventory < 10'000.0,
           "liquidation replay reduces positive inventory without crossing zero");
    expect(first.cumulative_abs_rate > 0.0,
           "liquidation replay accumulates non-zero executed quantity");
    expect(first.maximum_policy_difference < 1.0e-7,
           "RK4 and exact-flow decisions remain close throughout the replay");
}

void test_acquisition_symmetry() {
    const ReplayResult sell = run_replay(5'000.0);
    const ReplayResult buy = run_replay(-5'000.0);
    expect(sell.valid && buy.valid, "buy and sell replays remain valid");
    expect(std::abs(sell.final_inventory + buy.final_inventory) < 1.0e-10,
           "buy replay is the signed mirror of sell replay");
    expect(std::abs(sell.cumulative_abs_rate - buy.cumulative_abs_rate) < 1.0e-10,
           "buy and sell accumulate identical absolute rates");
}

} // namespace

int main() {
    test_deterministic_liquidation_replay();
    test_acquisition_symmetry();

    if (failures != 0) {
        std::cerr << failures << " replay test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "all deterministic replay tests passed\n";
    return EXIT_SUCCESS;
}

