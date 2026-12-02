#include "kinetic_hjb/engine.hpp"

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

kinetic_hjb::EngineConfig config(std::uint64_t max_age_ns = 0) {
    return kinetic_hjb::EngineConfig{
        .eta_0 = 1.0,
        .alpha = 0.1,
        .risk_aversion = 1.0e-4,
        .time_horizon_seconds = 5.0,
        .terminal_penalty = 0.01,
        .rho_min = 0.01,
        .eta_min = 0.01,
        .eta_max = 100.0,
        .max_state_age_ns = max_age_ns,
    };
}

kinetic_hjb::KineticState state(std::uint64_t timestamp_ns) {
    return kinetic_hjb::KineticState{
        .rho_lob = 1.0,
        .trace_sigma_lob = 0.1,
        .macro_volatility = 0.2,
        .timestamp_ns = timestamp_ns,
    };
}

void test_age_disabled_preserves_original_api() {
    kinetic_hjb::HJBExecutionEngine<> engine(config());
    expect(engine.try_update_friction(state(100)) == kinetic_hjb::UpdateResult::published,
           "untimed API publishes when age validation is disabled");
}

void test_clock_is_required_when_age_is_enabled() {
    kinetic_hjb::HJBExecutionEngine<> engine(config(50));
    expect(engine.try_update_friction(state(100)) ==
               kinetic_hjb::UpdateResult::clock_required,
           "untimed API cannot bypass configured age validation");
    expect(engine.current_metadata().generation == 0,
           "missing clock preserves the conservative snapshot");
}

void test_timed_publication_boundaries() {
    kinetic_hjb::HJBExecutionEngine<> engine(config(50));
    expect(engine.try_update_friction(state(101), 100) ==
               kinetic_hjb::UpdateResult::future_timestamp,
           "future timestamp is rejected");
    expect(engine.try_update_friction(state(49), 100) ==
               kinetic_hjb::UpdateResult::expired_state,
           "state older than the configured maximum is rejected");
    expect(engine.try_update_friction(state(50), 100) ==
               kinetic_hjb::UpdateResult::published,
           "state exactly at the age boundary is accepted");
}

void test_strict_timestamp_policy() {
    kinetic_hjb::HJBExecutionEngine<> engine(config());
    expect(engine.try_update_friction(state(10)) == kinetic_hjb::UpdateResult::published,
           "first timestamp is accepted");
    expect(engine.try_update_friction(state(10)) ==
               kinetic_hjb::UpdateResult::stale_timestamp,
           "equal timestamp is rejected by the strict default");
    expect(engine.try_update_friction(state(9)) ==
               kinetic_hjb::UpdateResult::stale_timestamp,
           "decreasing timestamp is always rejected");
}

void test_non_decreasing_timestamp_policy() {
    auto parameters = config();
    parameters.timestamp_policy = kinetic_hjb::TimestampPolicy::non_decreasing;
    kinetic_hjb::HJBExecutionEngine<> engine(parameters);

    expect(engine.try_update_friction(state(10)) == kinetic_hjb::UpdateResult::published,
           "first timestamp is accepted in non-decreasing mode");
    expect(engine.try_update_friction(state(10)) == kinetic_hjb::UpdateResult::published,
           "equal timestamp is accepted in non-decreasing mode");
    expect(engine.current_metadata().generation == 2,
           "equal timestamp publication advances the generation");
    expect(engine.try_update_friction(state(9)) ==
               kinetic_hjb::UpdateResult::stale_timestamp,
           "non-decreasing mode still rejects older timestamps");
}

} // namespace

int main() {
    test_age_disabled_preserves_original_api();
    test_clock_is_required_when_age_is_enabled();
    test_timed_publication_boundaries();
    test_strict_timestamp_policy();
    test_non_decreasing_timestamp_policy();

    if (failures != 0) {
        std::cerr << failures << " temporal test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "all temporal contract tests passed\n";
    return EXIT_SUCCESS;
}

