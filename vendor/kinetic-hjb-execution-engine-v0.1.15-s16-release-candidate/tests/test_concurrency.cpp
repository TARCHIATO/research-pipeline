#include "kinetic_hjb/engine.hpp"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <thread>

namespace {

constexpr std::uint64_t publication_count = 250'000;

kinetic_hjb::EngineConfig config() {
    return kinetic_hjb::EngineConfig{
        .eta_0 = 1.0,
        .alpha = 0.1,
        .risk_aversion = 1.0e-4,
        .time_horizon_seconds = 5.0,
        .terminal_penalty = 0.02,
        .rho_min = 0.01,
        .eta_min = 0.05,
        .eta_max = 50.0,
    };
}

kinetic_hjb::KineticState state_for(std::uint64_t timestamp) {
    const double selector = static_cast<double>(timestamp % 17U);
    return kinetic_hjb::KineticState{
        .rho_lob = 1.0 + selector * 0.01,
        .trace_sigma_lob = selector * 0.02,
        .macro_volatility = 0.1 + selector * 0.001,
        .timestamp_ns = timestamp,
    };
}

template <kinetic_hjb::SolverMethod Method>
bool run_contention_test() {
    kinetic_hjb::HJBExecutionEngine<64, Method> engine(config());
    std::atomic<bool> start{false};
    std::atomic<bool> producer_done{false};
    std::atomic<std::uint64_t> reader_failures{0};
    std::atomic<std::uint64_t> reads{0};

    std::thread producer([&] {
        while (!start.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
        for (std::uint64_t timestamp = 1; timestamp <= publication_count; ++timestamp) {
            if (engine.try_update_friction(state_for(timestamp)) !=
                kinetic_hjb::UpdateResult::published) {
                reader_failures.fetch_add(1, std::memory_order_relaxed);
            }
        }
        producer_done.store(true, std::memory_order_release);
    });

    std::thread consumer([&] {
        while (!start.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }

        std::uint64_t previous_generation = 0;
        do {
            const auto evaluation = engine.evaluate_optimal_rate(100.0, 2.5);
            const auto& metadata = evaluation.metadata;
            const bool identity_is_coherent =
                metadata.generation == 0 || metadata.generation == metadata.timestamp_ns;
            if (metadata.generation < previous_generation ||
                evaluation.status != kinetic_hjb::RateEvaluationStatus::valid ||
                !std::isfinite(evaluation.optimal_rate) || evaluation.optimal_rate < 0.0 ||
                metadata.eta_kin <= 0.0 || !identity_is_coherent) {
                reader_failures.fetch_add(1, std::memory_order_relaxed);
            }
            previous_generation = metadata.generation;
            reads.fetch_add(1, std::memory_order_relaxed);
        } while (!producer_done.load(std::memory_order_acquire));
    });

    start.store(true, std::memory_order_release);
    producer.join();
    consumer.join();

    const auto final_metadata = engine.current_metadata();
    const bool final_snapshot_is_latest = final_metadata.generation == publication_count &&
                                          final_metadata.timestamp_ns == publication_count;
    const bool reader_was_active = reads.load(std::memory_order_relaxed) > 0;
    return final_snapshot_is_latest && reader_was_active &&
           reader_failures.load(std::memory_order_relaxed) == 0;
}

} // namespace

int main() {
    const bool rk4_passed = run_contention_test<kinetic_hjb::SolverMethod::rk4>();
    const bool exact_passed = run_contention_test<
        kinetic_hjb::SolverMethod::exact_frozen_coefficients>();
    if (!rk4_passed || !exact_passed) {
        std::cerr << "SPSC contention test failed for at least one solver policy\n";
        return EXIT_FAILURE;
    }
    std::cout << "SPSC contention tests passed for both solver policies\n";
    return EXIT_SUCCESS;
}
