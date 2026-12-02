#include "kinetic_hjb/engine.hpp"

#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string_view>

namespace {

int failures = 0;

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

double quiet_nan() {
    std::uint64_t bits = UINT64_C(0x7ff8000000000000);
    __asm__ __volatile__("" : "+r"(bits));
    return std::bit_cast<double>(bits);
}

kinetic_hjb::EngineConfig config() {
    return kinetic_hjb::EngineConfig{
        .eta_0 = 1.0,
        .alpha = 0.0,
        .risk_aversion = 0.0,
        .time_horizon_seconds = 2.0,
        .terminal_penalty = 1.0,
        .rho_min = 0.01,
        .eta_min = 0.1,
        .eta_max = 10.0,
    };
}

kinetic_hjb::KineticState state() {
    return kinetic_hjb::KineticState{
        .rho_lob = 2.0,
        .trace_sigma_lob = 0.0,
        .macro_volatility = 0.0,
        .timestamp_ns = 42,
    };
}

void test_coherent_evaluation() {
    kinetic_hjb::HJBExecutionEngine<> engine(config());
    engine.update_friction(state());

    const auto evaluation = engine.evaluate_optimal_rate(50.0, 1.0);
    expect(evaluation.status == kinetic_hjb::RateEvaluationStatus::valid,
           "finite query returns a valid evaluation");
    expect(evaluation.metadata.generation == 1,
           "evaluation carries the generation used for the rate");
    expect(evaluation.metadata.timestamp_ns == state().timestamp_ns,
           "evaluation carries the source timestamp used for the rate");
    expect_near(evaluation.metadata.eta_kin, 0.5, 1.0e-15,
                "evaluation carries the friction used for the rate");
    expect_near(evaluation.optimal_rate,
                evaluation.riccati_coefficient * 50.0 /
                    (2.0 * evaluation.metadata.eta_kin),
                1.0e-15,
                "rate and diagnostic coefficients are internally coherent");
    expect_near(evaluation.optimal_rate,
                engine.get_optimal_rate(50.0, 1.0),
                1.0e-15,
                "coherent evaluation agrees with the minimal hot-path API");
}

void test_invalid_query_preserves_metadata() {
    kinetic_hjb::HJBExecutionEngine<> engine(config());
    engine.update_friction(state());

    const auto evaluation = engine.evaluate_optimal_rate(quiet_nan(), 1.0);
    expect(evaluation.status == kinetic_hjb::RateEvaluationStatus::invalid_query,
           "non-finite query is diagnosed");
    expect_near(evaluation.optimal_rate, 0.0, 0.0, "invalid query returns a safe zero rate");
    expect_near(evaluation.riccati_coefficient,
                0.0,
                0.0,
                "invalid query does not expose a misleading coefficient");
    expect(evaluation.metadata.generation == 1,
           "invalid query still identifies the active market snapshot");
}

void test_rate_overflow_is_diagnosed() {
    kinetic_hjb::HJBExecutionEngine<> engine(config());
    engine.update_friction(state());
    const auto evaluation =
        engine.evaluate_optimal_rate(std::numeric_limits<double>::max(), 2.0);
    expect(evaluation.status == kinetic_hjb::RateEvaluationStatus::non_finite_rate,
           "finite inputs whose product overflows are diagnosed");
    expect_near(evaluation.optimal_rate, 0.0, 0.0, "overflow returns a safe zero rate");
    expect(evaluation.riccati_coefficient > 0.0,
           "overflow diagnostic retains the finite Riccati coefficient");
}

void test_status_names() {
    expect(kinetic_hjb::to_string(kinetic_hjb::RateEvaluationStatus::valid) == "valid",
           "valid evaluation status has a stable name");
    expect(kinetic_hjb::to_string(static_cast<kinetic_hjb::RateEvaluationStatus>(255)) ==
               "unknown",
           "unknown evaluation status has a safe name");
}

} // namespace

int main() {
    test_coherent_evaluation();
    test_invalid_query_preserves_metadata();
    test_rate_overflow_is_diagnosed();
    test_status_names();

    if (failures != 0) {
        std::cerr << failures << " evaluation test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "all coherent evaluation tests passed\n";
    return EXIT_SUCCESS;
}
