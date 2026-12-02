#include "kinetic_hjb/engine.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <new>

namespace {

std::atomic<std::uint64_t> allocation_count{0};
std::atomic<bool> count_allocations{false};

} // namespace

void* operator new(std::size_t size) {
    if (count_allocations.load(std::memory_order_relaxed)) {
        allocation_count.fetch_add(1, std::memory_order_relaxed);
    }
    if (void* memory = std::malloc(size)) {
        return memory;
    }
    throw std::bad_alloc();
}

void* operator new[](std::size_t size) {
    return ::operator new(size);
}

void operator delete(void* memory) noexcept {
    std::free(memory);
}

void operator delete[](void* memory) noexcept {
    std::free(memory);
}

void operator delete(void* memory, std::size_t) noexcept {
    std::free(memory);
}

void operator delete[](void* memory, std::size_t) noexcept {
    std::free(memory);
}

namespace {

kinetic_hjb::EngineConfig config() {
    return kinetic_hjb::EngineConfig{
        .eta_0 = 1.0,
        .alpha = 0.2,
        .risk_aversion = 1.0e-5,
        .time_horizon_seconds = 10.0,
        .terminal_penalty = 0.01,
        .rho_min = 0.001,
        .eta_min = 0.01,
        .eta_max = 100.0,
    };
}

template <kinetic_hjb::SolverMethod Method>
bool hot_path_has_no_allocations() {
    kinetic_hjb::HJBExecutionEngine<64, Method> engine(config());
    kinetic_hjb::KineticState state{
        .rho_lob = 2.0,
        .trace_sigma_lob = 0.1,
        .macro_volatility = 0.2,
        .timestamp_ns = 1,
    };

    allocation_count.store(0, std::memory_order_relaxed);
    count_allocations.store(true, std::memory_order_release);

    double rate_sum = 0.0;
    for (std::uint64_t iteration = 1; iteration <= 50'000; ++iteration) {
        state.timestamp_ns = iteration;
        engine.update_friction(state);
        rate_sum += engine.get_optimal_rate(100.0, 5.0);
        rate_sum += engine.evaluate_optimal_rate(100.0, 5.0).optimal_rate;
    }

    count_allocations.store(false, std::memory_order_release);
    const auto allocations = allocation_count.load(std::memory_order_relaxed);
    return allocations == 0 && rate_sum > 0.0;
}

} // namespace

int main() {
    const bool rk4_passed =
        hot_path_has_no_allocations<kinetic_hjb::SolverMethod::rk4>();
    const bool exact_passed = hot_path_has_no_allocations<
        kinetic_hjb::SolverMethod::exact_frozen_coefficients>();
    if (!rk4_passed || !exact_passed) {
        std::cerr << "at least one solver policy performed a hot-path allocation\n";
        return EXIT_FAILURE;
    }
    std::cout << "hot-path allocation tests passed for both solver policies\n";
    return EXIT_SUCCESS;
}
