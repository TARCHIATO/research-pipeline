#include "kinetic_hjb/engine.hpp"
#include "kinetic_hjb/riccati.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <string_view>

namespace {

static_assert(sizeof(kinetic_hjb::detail::RiccatiSnapshot<32>) == 320);
static_assert(sizeof(kinetic_hjb::detail::RiccatiSnapshot<64>) == 576);
static_assert(sizeof(kinetic_hjb::detail::RiccatiSnapshot<128>) == 1'088);

int failures = 0;

void expect(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++failures;
    }
}

kinetic_hjb::EngineConfig config() {
    return kinetic_hjb::EngineConfig{
        .eta_0 = 2.0,
        .alpha = 0.0,
        .risk_aversion = 0.02,
        .time_horizon_seconds = 20.0,
        .terminal_penalty = 0.4,
        .rho_min = 1.0,
        .eta_min = 2.0,
        .eta_max = 2.0,
    };
}

kinetic_hjb::KineticState state() {
    return kinetic_hjb::KineticState{
        .rho_lob = 1.0,
        .trace_sigma_lob = 0.0,
        .macro_volatility = 0.35,
        .timestamp_ns = 1,
    };
}

double analytic_a(double tau) {
    const auto parameters = config();
    const double eta = parameters.eta_min;
    const double sigma = state().macro_volatility;
    const double a0 = 2.0 * parameters.terminal_penalty;
    const double equilibrium = 2.0 * sigma * std::sqrt(parameters.risk_aversion * eta);
    const double decay = sigma * std::sqrt(parameters.risk_aversion / eta);
    const double ratio = (a0 - equilibrium) / (a0 + equilibrium);
    const double exponential = std::exp(-2.0 * decay * tau);
    return equilibrium * (1.0 + ratio * exponential) /
           (1.0 - ratio * exponential);
}

struct Errors final {
    double rk4_nodes{};
    double exact_nodes{};
    double exact_interpolation{};
};

template <std::size_t NumSteps>
Errors measure_errors() {
    kinetic_hjb::detail::RiccatiSnapshot<NumSteps> rk4{};
    kinetic_hjb::detail::RiccatiSnapshot<NumSteps> exact{};
    const auto parameters = config();
    const auto input = state();

    expect(kinetic_hjb::detail::build_snapshot<kinetic_hjb::SolverMethod::rk4>(
               parameters, input, 1, rk4),
           "RK4 grid must build for every qualified size");
    expect(kinetic_hjb::detail::build_snapshot<
               kinetic_hjb::SolverMethod::exact_frozen_coefficients>(
               parameters, input, 1, exact),
           "exact grid must build for every qualified size");

    Errors errors{};
    const double dt = parameters.time_horizon_seconds / static_cast<double>(NumSteps - 1);
    for (std::size_t index = 0; index < NumSteps; ++index) {
        const double expected = analytic_a(static_cast<double>(index) * dt);
        const double scale = std::max(1.0, std::abs(expected));
        errors.rk4_nodes =
            std::max(errors.rk4_nodes, std::abs(rk4.a[index] - expected) / scale);
        errors.exact_nodes =
            std::max(errors.exact_nodes, std::abs(exact.a[index] - expected) / scale);
    }

    for (std::size_t index = 0; index + 1 < NumSteps; ++index) {
        const double tau = (static_cast<double>(index) + 0.5) * dt;
        const double elapsed = parameters.time_horizon_seconds - tau;
        const double expected = analytic_a(tau);
        const double interpolated = kinetic_hjb::detail::interpolate_a(
            exact, elapsed, parameters.time_horizon_seconds);
        const double scale = std::max(1.0, std::abs(expected));
        errors.exact_interpolation = std::max(
            errors.exact_interpolation, std::abs(interpolated - expected) / scale);
    }
    return errors;
}

void test_convergence() {
    const Errors at_32 = measure_errors<32>();
    const Errors at_64 = measure_errors<64>();
    const Errors at_128 = measure_errors<128>();

    expect(at_64.rk4_nodes < at_32.rk4_nodes,
           "RK4 node error decreases from 32 to 64 nodes");
    expect(at_128.rk4_nodes < at_64.rk4_nodes,
           "RK4 node error decreases from 64 to 128 nodes");
    expect(at_32.exact_nodes < 5.0e-14 && at_64.exact_nodes < 5.0e-14 &&
               at_128.exact_nodes < 5.0e-14,
           "exact flow remains near machine precision for all grid sizes");
    expect(at_64.exact_interpolation < at_32.exact_interpolation,
           "interpolation error decreases from 32 to 64 nodes");
    expect(at_128.exact_interpolation < at_64.exact_interpolation,
           "interpolation error decreases from 64 to 128 nodes");
    expect(at_64.exact_interpolation * 3.0 < at_32.exact_interpolation,
           "doubling nodes yields approximately second-order interpolation improvement");
    expect(at_128.exact_interpolation * 3.0 < at_64.exact_interpolation,
           "second-order interpolation trend persists at 128 nodes");
}

void test_public_engine_specializations() {
    kinetic_hjb::HJBExecutionEngine<32> engine_32(config());
    kinetic_hjb::HJBExecutionEngine<128> engine_128(config());
    engine_32.update_friction(state());
    engine_128.update_friction(state());

    const double rate_32 = engine_32.get_optimal_rate(100.0, 10.0);
    const double rate_128 = engine_128.get_optimal_rate(100.0, 10.0);
    expect(rate_32 > 0.0 && rate_128 > 0.0,
           "public engine specializations produce finite positive sell rates");
    const double expected_rate = analytic_a(10.0) * 100.0 / (2.0 * config().eta_min);
    const double error_32 = std::abs(rate_32 - expected_rate) / expected_rate;
    const double error_128 = std::abs(rate_128 - expected_rate) / expected_rate;
    expect(error_32 < 5.0e-4,
           "32-node public engine remains within its measured interior-query tolerance");
    expect(error_128 < 3.0e-5,
           "128-node public engine remains within its measured interior-query tolerance");
}

} // namespace

int main() {
    test_convergence();
    test_public_engine_specializations();

    if (failures != 0) {
        std::cerr << failures << " grid-size test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "all grid-size tests passed\n";
    return EXIT_SUCCESS;
}
