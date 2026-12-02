#include "kinetic_hjb/riccati.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string_view>

namespace {

int failures = 0;

double quiet_nan() {
    std::uint64_t bits = UINT64_C(0x7ff8000000000000);
    __asm__ __volatile__("" : "+r"(bits));
    return std::bit_cast<double>(bits);
}

void expect(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++failures;
    }
}

void expect_near(double actual, double expected, double tolerance, std::string_view message) {
    if (std::abs(actual - expected) > tolerance) {
        std::cerr << "FAIL: " << message << " (actual=" << actual
                  << ", expected=" << expected << ")\n";
        ++failures;
    }
}

kinetic_hjb::EngineConfig config() {
    return kinetic_hjb::EngineConfig{
        .eta_0 = 2.0,
        .alpha = 0.5,
        .risk_aversion = 0.0,
        .time_horizon_seconds = 1.0,
        .terminal_penalty = 0.05,
        .rho_min = 0.01,
        .eta_min = 0.25,
        .eta_max = 100.0,
    };
}

kinetic_hjb::KineticState state() {
    return kinetic_hjb::KineticState{
        .rho_lob = 4.0,
        .trace_sigma_lob = 2.0,
        .macro_volatility = 0.2,
        .timestamp_ns = 42,
    };
}

void test_state_validation() {
    auto input = state();
    expect(kinetic_hjb::detail::is_valid_state(input), "nominal state is valid");

    input.rho_lob = -1.0;
    expect(!kinetic_hjb::detail::is_valid_state(input), "negative density is invalid");

    input = state();
    input.macro_volatility = quiet_nan();
    expect(!kinetic_hjb::detail::is_valid_state(input), "NaN volatility is invalid");
}

void test_friction() {
    auto parameters = config();
    auto input = state();
    expect_near(kinetic_hjb::detail::compute_eta_kin(parameters, input),
                1.0,
                1.0e-15,
                "friction follows the calibrated formula");

    input.rho_lob = 1.0e9;
    expect_near(kinetic_hjb::detail::compute_eta_kin(parameters, input),
                parameters.eta_min,
                0.0,
                "friction is clamped to eta_min");

    input.rho_lob = 0.0;
    input.trace_sigma_lob = 1.0e9;
    expect_near(kinetic_hjb::detail::compute_eta_kin(parameters, input),
                parameters.eta_max,
                0.0,
                "friction is clamped to eta_max");

    input = state();
    input.trace_sigma_lob = -100.0;
    expect_near(kinetic_hjb::detail::compute_eta_kin(parameters, input),
                0.5,
                1.0e-15,
                "negative microstructure trace contributes zero turbulence");
}

void test_zero_risk_solution() {
    constexpr std::size_t steps = 64;
    const auto parameters = config();
    const auto input = state();
    kinetic_hjb::detail::RiccatiSnapshot<steps> snapshot{};

    expect(kinetic_hjb::detail::build_riccati_snapshot(parameters, input, 7, snapshot),
           "stable grid is constructed");
    expect_near(snapshot.a[0],
                2.0 * parameters.terminal_penalty,
                0.0,
                "terminal condition is A(0) = 2 Phi");

    const double a0 = 2.0 * parameters.terminal_penalty;
    const double expected_at_horizon =
        a0 / (1.0 + a0 * parameters.time_horizon_seconds / (2.0 * snapshot.eta_kin));
    expect_near(snapshot.a.back(), expected_at_horizon, 1.0e-12, "RK4 matches zero-risk solution");
    expect(snapshot.timestamp_ns == input.timestamp_ns, "snapshot preserves source timestamp");
    expect(snapshot.generation == 7, "snapshot preserves generation");
}

void test_interpolation_and_time_clamp() {
    constexpr std::size_t steps = 3;
    kinetic_hjb::detail::RiccatiSnapshot<steps> snapshot{};
    snapshot.a = {10.0, 20.0, 30.0};

    expect_near(kinetic_hjb::detail::interpolate_a(snapshot, -1.0, 2.0),
                30.0,
                0.0,
                "negative elapsed time clamps to start of schedule");
    expect_near(kinetic_hjb::detail::interpolate_a(snapshot, 1.5, 2.0),
                15.0,
                0.0,
                "interpolation uses remaining time");
    expect_near(kinetic_hjb::detail::interpolate_a(snapshot, 3.0, 2.0),
                10.0,
                0.0,
                "elapsed time beyond horizon clamps to terminal condition");
}

void test_unstable_grid_is_rejected() {
    auto parameters = config();
    parameters.terminal_penalty = 1.0e300;
    kinetic_hjb::detail::RiccatiSnapshot<64> snapshot{};
    expect(!kinetic_hjb::detail::build_riccati_snapshot(parameters, state(), 1, snapshot),
           "overflowing explicit integration is rejected");
}

} // namespace

int main() {
    test_state_validation();
    test_friction();
    test_zero_risk_solution();
    test_interpolation_and_time_clamp();
    test_unstable_grid_is_rejected();

    if (failures != 0) {
        std::cerr << failures << " test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "all numerical tests passed\n";
    return EXIT_SUCCESS;
}
