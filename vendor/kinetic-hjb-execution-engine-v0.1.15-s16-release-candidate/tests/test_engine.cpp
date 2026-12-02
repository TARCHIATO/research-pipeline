#include "kinetic_hjb/engine.hpp"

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
        .eta_0 = 1.0,
        .alpha = 0.25,
        .risk_aversion = 0.0,
        .time_horizon_seconds = 2.0,
        .terminal_penalty = 0.1,
        .rho_min = 0.01,
        .eta_min = 0.1,
        .eta_max = 10.0,
    };
}

kinetic_hjb::KineticState state(std::uint64_t timestamp = 1) {
    return kinetic_hjb::KineticState{
        .rho_lob = 2.0,
        .trace_sigma_lob = 0.0,
        .macro_volatility = 0.0,
        .timestamp_ns = timestamp,
    };
}

void test_initial_snapshot() {
    const kinetic_hjb::HJBExecutionEngine<> engine(config());
    const auto metadata = engine.current_metadata();
    expect_near(metadata.eta_kin, config().eta_max, 0.0, "initial friction is conservative");
    expect(metadata.generation == 0, "initial generation is zero");
    expect(metadata.timestamp_ns == 0, "initial timestamp is zero");
}

void test_update_and_control_sign() {
    kinetic_hjb::HJBExecutionEngine<> engine(config());
    expect(engine.try_update_friction(state()) == kinetic_hjb::UpdateResult::published,
           "valid state is published");

    const auto metadata = engine.current_metadata();
    expect_near(metadata.eta_kin, 0.5, 1.0e-15, "published friction is visible");
    expect(metadata.generation == 1, "first publication has generation one");

    const double sell_rate = engine.get_optimal_rate(50.0, 1.0);
    const double buy_rate = engine.get_optimal_rate(-50.0, 1.0);
    expect(sell_rate > 0.0, "positive inventory produces a sell rate");
    expect(buy_rate < 0.0, "negative inventory produces a buy rate");
    expect_near(buy_rate, -sell_rate, 1.0e-15, "control is antisymmetric in inventory");
    expect_near(engine.get_optimal_rate(0.0, 1.0), 0.0, 0.0, "zero inventory returns zero");
}

void test_terminal_rate() {
    kinetic_hjb::HJBExecutionEngine<> engine(config());
    engine.update_friction(state());

    const double expected = config().terminal_penalty * 10.0 / 0.5;
    expect_near(engine.get_optimal_rate(10.0, config().time_horizon_seconds),
                expected,
                1.0e-14,
                "terminal rate uses A(0) = 2 Phi");
    expect_near(engine.get_optimal_rate(10.0, config().time_horizon_seconds + 1.0),
                expected,
                1.0e-14,
                "time beyond horizon is clamped");
}

void test_rejections_freeze_last_snapshot() {
    kinetic_hjb::HJBExecutionEngine<> engine(config());
    expect(engine.try_update_friction(state(10)) == kinetic_hjb::UpdateResult::published,
           "first ordered state is accepted");
    const auto accepted = engine.current_metadata();

    expect(engine.try_update_friction(state(10)) == kinetic_hjb::UpdateResult::stale_timestamp,
           "duplicate timestamp is rejected");
    expect(engine.try_update_friction(state(9)) == kinetic_hjb::UpdateResult::stale_timestamp,
           "older timestamp is rejected");

    auto invalid = state(11);
    invalid.rho_lob = quiet_nan();
    expect(engine.try_update_friction(invalid) == kinetic_hjb::UpdateResult::invalid_state,
           "invalid state is rejected");

    const auto after_rejections = engine.current_metadata();
    expect(after_rejections.generation == accepted.generation,
           "rejections preserve the last published generation");
    expect(after_rejections.timestamp_ns == accepted.timestamp_ns,
           "rejections preserve the last published timestamp");
}

void test_invalid_query() {
    kinetic_hjb::HJBExecutionEngine<> engine(config());
    const double nan = quiet_nan();
    expect_near(engine.get_optimal_rate(nan, 0.0), 0.0, 0.0, "NaN inventory is safe");
    expect_near(engine.get_optimal_rate(1.0, nan), 0.0, 0.0, "NaN time is safe");
}

} // namespace

int main() {
    test_initial_snapshot();
    test_update_and_control_sign();
    test_terminal_rate();
    test_rejections_freeze_last_snapshot();
    test_invalid_query();

    if (failures != 0) {
        std::cerr << failures << " test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "all engine tests passed\n";
    return EXIT_SUCCESS;
}
