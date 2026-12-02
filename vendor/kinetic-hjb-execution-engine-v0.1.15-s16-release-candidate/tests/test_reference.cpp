#include "kinetic_hjb/riccati.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <string_view>

namespace {

int failures = 0;

void expect(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++failures;
    }
}

double analytic_a(double tau,
                  double a0,
                  double eta,
                  double risk_aversion,
                  double sigma) {
    if (risk_aversion == 0.0 || sigma == 0.0) {
        return a0 / (1.0 + a0 * tau / (2.0 * eta));
    }

    const double equilibrium = 2.0 * sigma * std::sqrt(risk_aversion * eta);
    const double decay = sigma * std::sqrt(risk_aversion / eta);
    const double ratio = (a0 - equilibrium) / (a0 + equilibrium);
    const double exponential = std::exp(-2.0 * decay * tau);
    return equilibrium * (1.0 + ratio * exponential) /
           (1.0 - ratio * exponential);
}

struct Calibration final {
    double eta;
    double risk_aversion;
    double sigma;
    double horizon;
    double terminal_penalty;
};

void verify_calibration(const Calibration& calibration) {
    constexpr std::size_t steps = 64;
    const kinetic_hjb::EngineConfig config{
        .eta_0 = calibration.eta,
        .alpha = 0.0,
        .risk_aversion = calibration.risk_aversion,
        .time_horizon_seconds = calibration.horizon,
        .terminal_penalty = calibration.terminal_penalty,
        .rho_min = 1.0,
        .eta_min = calibration.eta,
        .eta_max = calibration.eta,
    };
    const kinetic_hjb::KineticState state{
        .rho_lob = 1.0,
        .trace_sigma_lob = 0.0,
        .macro_volatility = calibration.sigma,
        .timestamp_ns = 1,
    };
    kinetic_hjb::detail::RiccatiSnapshot<steps> snapshot{};
    kinetic_hjb::detail::RiccatiSnapshot<steps> exact_snapshot{};
    expect(kinetic_hjb::detail::build_riccati_snapshot(config, state, 1, snapshot),
           "reference calibration must integrate");
    expect(kinetic_hjb::detail::build_snapshot<
               kinetic_hjb::SolverMethod::exact_frozen_coefficients>(
               config, state, 1, exact_snapshot),
           "exact frozen-coefficient calibration must integrate");

    const double dt = calibration.horizon / static_cast<double>(steps - 1);
    const double a0 = 2.0 * calibration.terminal_penalty;
    for (std::size_t index = 0; index < steps; ++index) {
        const double expected = analytic_a(static_cast<double>(index) * dt,
                                           a0,
                                           calibration.eta,
                                           calibration.risk_aversion,
                                           calibration.sigma);
        const double scale = std::max(1.0, std::abs(expected));
        const double relative_error = std::abs(snapshot.a[index] - expected) / scale;
        expect(relative_error < 2.0e-9, "RK4 grid must match the analytical oracle");
        const double exact_error = std::abs(exact_snapshot.a[index] - expected) / scale;
        expect(exact_error < 2.0e-14,
               "exact flow grid must match the analytical oracle near machine precision");
    }

    double maximum_interpolation_error = 0.0;
    for (std::size_t index = 0; index + 1 < steps; ++index) {
        const double tau = (static_cast<double>(index) + 0.5) * dt;
        const double current_time = calibration.horizon - tau;
        const double interpolated =
            kinetic_hjb::detail::interpolate_a(snapshot, current_time, calibration.horizon);
        const double expected = analytic_a(tau,
                                           a0,
                                           calibration.eta,
                                           calibration.risk_aversion,
                                           calibration.sigma);
        const double scale = std::max(1.0, std::abs(expected));
        maximum_interpolation_error =
            std::max(maximum_interpolation_error, std::abs(interpolated - expected) / scale);
    }
    constexpr double interpolation_tolerance = 2.0e-4;
    if (maximum_interpolation_error >= interpolation_tolerance) {
        std::cerr << "calibration interpolation error=" << maximum_interpolation_error
                  << " eta=" << calibration.eta << " lambda=" << calibration.risk_aversion
                  << " sigma=" << calibration.sigma << " T=" << calibration.horizon << '\n';
        ++failures;
    }
}

void test_exact_flow_handles_stiff_terminal_penalty() {
    constexpr std::size_t steps = 64;
    const kinetic_hjb::EngineConfig config{
        .eta_0 = 1.0,
        .alpha = 0.0,
        .risk_aversion = 1.0e-4,
        .time_horizon_seconds = 300.0,
        .terminal_penalty = 1.0e6,
        .rho_min = 1.0,
        .eta_min = 1.0,
        .eta_max = 1.0,
    };
    const kinetic_hjb::KineticState state{
        .rho_lob = 1.0,
        .trace_sigma_lob = 0.0,
        .macro_volatility = 0.2,
        .timestamp_ns = 1,
    };
    kinetic_hjb::detail::RiccatiSnapshot<steps> rk4_snapshot{};
    kinetic_hjb::detail::RiccatiSnapshot<steps> exact_snapshot{};

    expect(!kinetic_hjb::detail::build_snapshot<kinetic_hjb::SolverMethod::rk4>(
               config, state, 1, rk4_snapshot),
           "explicit RK4 rejects the deliberately stiff calibration");
    expect(kinetic_hjb::detail::build_snapshot<
               kinetic_hjb::SolverMethod::exact_frozen_coefficients>(
               config, state, 1, exact_snapshot),
           "exact flow remains stable for a stiff positive calibration");
    expect(kinetic_hjb::detail::is_finite_positive(exact_snapshot.a.back()),
           "exact stiff solution remains finite and positive");
}

void test_reference_matrix() {
    constexpr std::array calibrations{
        Calibration{1.0, 0.0, 0.2, 1.0, 0.05},
        Calibration{0.5, 1.0e-4, 0.2, 5.0, 0.02},
        Calibration{2.0, 1.0e-3, 0.5, 10.0, 0.1},
        Calibration{10.0, 0.01, 0.1, 30.0, 0.5},
        Calibration{0.25, 0.1, 0.8, 2.0, 0.01},
    };
    for (const auto& calibration : calibrations) {
        verify_calibration(calibration);
    }
}

void test_friction_monotonicity() {
    const kinetic_hjb::EngineConfig config{
        .eta_0 = 1.0,
        .alpha = 0.5,
        .risk_aversion = 0.0,
        .time_horizon_seconds = 1.0,
        .terminal_penalty = 0.01,
        .rho_min = 0.01,
        .eta_min = 1.0e-6,
        .eta_max = 1.0e6,
    };
    kinetic_hjb::KineticState state{
        .rho_lob = 1.0,
        .trace_sigma_lob = 0.0,
        .macro_volatility = 0.0,
        .timestamp_ns = 1,
    };

    const double baseline = kinetic_hjb::detail::compute_eta_kin(config, state);
    state.rho_lob = 2.0;
    const double denser_book = kinetic_hjb::detail::compute_eta_kin(config, state);
    state.rho_lob = 1.0;
    state.trace_sigma_lob = 1.0;
    const double turbulent_book = kinetic_hjb::detail::compute_eta_kin(config, state);

    expect(denser_book < baseline, "greater density must reduce friction before clamping");
    expect(turbulent_book > baseline,
           "greater non-negative microstructure turbulence must increase friction");
}

} // namespace

int main() {
    test_reference_matrix();
    test_exact_flow_handles_stiff_terminal_penalty();
    test_friction_monotonicity();

    if (failures != 0) {
        std::cerr << failures << " reference test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "all analytical reference tests passed\n";
    return EXIT_SUCCESS;
}
