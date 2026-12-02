#include "kinetic_hjb/engine.hpp"

#include <atomic>
#include <bit>
#include <cstdlib>
#include <iostream>
#include <string_view>
#include <thread>

namespace {

using InstrumentedEngine =
    kinetic_hjb::HJBExecutionEngine<64, kinetic_hjb::SolverMethod::rk4,
                                    kinetic_hjb::UpdateCounterPolicy::enabled>;

int failures = 0;

void expect(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++failures;
    }
}

double quiet_nan() {
    std::uint64_t bits = UINT64_C(0x7ff8000000000000);
    __asm__ __volatile__("" : "+r"(bits));
    return std::bit_cast<double>(bits);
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

void test_disabled_policy_has_no_observable_counters() {
    kinetic_hjb::HJBExecutionEngine<> engine(config());
    expect(engine.try_update_friction(state(1)) == kinetic_hjb::UpdateResult::published,
           "default engine still publishes");
    expect(engine.try_update_friction(state(1)) == kinetic_hjb::UpdateResult::stale_timestamp,
           "default engine still rejects stale input");

    const auto counters = engine.update_counters();
    expect(counters.total() == 0, "disabled counters remain compile-time no-ops");
    expect(sizeof(engine) < sizeof(InstrumentedEngine),
           "disabled policy does not reserve the diagnostics cache-line");
}

void test_each_public_result_is_counted_once() {
    InstrumentedEngine engine(config(50));

    expect(engine.try_update_friction(state(50)) == kinetic_hjb::UpdateResult::clock_required,
           "missing clock is reported");

    auto invalid = state(50);
    invalid.rho_lob = quiet_nan();
    expect(engine.try_update_friction(invalid, 100) == kinetic_hjb::UpdateResult::invalid_state,
           "invalid state is reported");
    expect(engine.try_update_friction(state(101), 100) ==
               kinetic_hjb::UpdateResult::future_timestamp,
           "future state is reported");
    expect(engine.try_update_friction(state(49), 100) == kinetic_hjb::UpdateResult::expired_state,
           "expired state is reported");
    expect(engine.try_update_friction(state(50), 100) == kinetic_hjb::UpdateResult::published,
           "boundary-age state is published");
    expect(engine.try_update_friction(state(50), 100) == kinetic_hjb::UpdateResult::stale_timestamp,
           "duplicate state is stale under the default policy");

    engine.update_friction(state(60), 100);

    const auto counters = engine.update_counters();
    expect(counters.published == 2, "both successful public calls are counted");
    expect(counters.invalid_state == 1, "invalid input is counted once");
    expect(counters.stale_timestamp == 1, "stale input is counted once");
    expect(counters.clock_required == 1, "missing clock is counted once");
    expect(counters.future_timestamp == 1, "future timestamp is counted once");
    expect(counters.expired_state == 1, "expired state is counted once");
    expect(counters.unstable_integration == 0, "stable scenario has no solver rejection");
    expect(counters.total() == 7, "one outcome is counted per public update call");
    expect(counters.rejected() == 5, "rejected total excludes publications");
}

void test_unstable_integration_is_counted() {
    auto parameters = config();
    parameters.risk_aversion = 0.0;
    parameters.time_horizon_seconds = 1.0;
    parameters.terminal_penalty = 1.0e6;
    parameters.rho_min = 1.0e-12;
    parameters.eta_min = 1.0e-12;
    parameters.eta_max = 1.0e300;
    InstrumentedEngine engine(parameters);

    auto hostile = state(1);
    hostile.rho_lob = 1.0e12;
    hostile.trace_sigma_lob = 0.0;
    hostile.macro_volatility = 0.0;
    expect(engine.try_update_friction(hostile) == kinetic_hjb::UpdateResult::unstable_integration,
           "stiff RK4 update is rejected");

    const auto counters = engine.update_counters();
    expect(counters.unstable_integration == 1, "solver rejection is counted");
    expect(counters.total() == 1, "solver rejection is the only recorded outcome");
    expect(engine.current_metadata().generation == 0,
           "solver rejection preserves the conservative snapshot");
}

void test_supervisor_can_read_while_producer_updates() {
    constexpr std::uint64_t publication_count = 100'000;
    InstrumentedEngine engine(config());
    std::atomic<bool> producer_done{false};
    std::atomic<bool> observation_valid{true};

    std::thread producer([&] {
        for (std::uint64_t timestamp = 1; timestamp <= publication_count; ++timestamp) {
            if (engine.try_update_friction(state(timestamp)) !=
                kinetic_hjb::UpdateResult::published) {
                observation_valid.store(false, std::memory_order_relaxed);
                break;
            }
        }
        producer_done.store(true, std::memory_order_release);
    });

    std::thread supervisor([&] {
        std::uint64_t previous = 0;
        while (!producer_done.load(std::memory_order_acquire)) {
            const auto observed = engine.update_counters();
            if (observed.published < previous || observed.rejected() != 0) {
                observation_valid.store(false, std::memory_order_relaxed);
                break;
            }
            previous = observed.published;
        }
    });

    producer.join();
    supervisor.join();

    const auto final = engine.update_counters();
    expect(observation_valid.load(std::memory_order_relaxed),
           "relaxed snapshots remain monotonic for a single producer");
    expect(final.published == publication_count, "supervision does not lose producer outcomes");
    expect(final.total() == publication_count,
           "concurrent counter snapshot preserves the final total");
}

} // namespace

int main() {
    test_disabled_policy_has_no_observable_counters();
    test_each_public_result_is_counted_once();
    test_unstable_integration_is_counted();
    test_supervisor_can_read_while_producer_updates();

    if (failures != 0) {
        std::cerr << failures << " diagnostics test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "all diagnostics tests passed\n";
    return EXIT_SUCCESS;
}
