#include "FilteredMartingaleEngine.h"

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <new>

namespace {

std::atomic<bool> track_allocations{false};
std::atomic<std::size_t> allocation_count{0U};

void record_allocation() noexcept {
    if (track_allocations.load(std::memory_order_relaxed)) {
        allocation_count.fetch_add(1U, std::memory_order_relaxed);
    }
}

[[nodiscard]] void* allocate(const std::size_t size) {
    record_allocation();
    if (void* const memory = std::malloc(size); memory != nullptr) {
        return memory;
    }
    throw std::bad_alloc{};
}

}  // namespace

void* operator new(const std::size_t size) {
    return allocate(size);
}

void* operator new[](const std::size_t size) {
    return allocate(size);
}

void operator delete(void* const memory) noexcept {
    std::free(memory);
}

void operator delete[](void* const memory) noexcept {
    std::free(memory);
}

void operator delete(void* const memory, std::size_t) noexcept {
    std::free(memory);
}

void operator delete[](void* const memory, std::size_t) noexcept {
    std::free(memory);
}

int main() {
    using macro_scale_bridge::FilteredMartingaleEngine;
    using macro_scale_bridge::KineticState;
    using macro_scale_bridge::kWarmupTicks;

    auto engine = std::make_unique<FilteredMartingaleEngine>();
    double log_price = std::log(100.0);
    std::int64_t timestamp_ns{};

    track_allocations.store(true, std::memory_order_relaxed);
    for (std::size_t index = 0U; index < kWarmupTicks + 1000U; ++index) {
        const double phase = static_cast<double>(index);
        log_price += 0.00001 * std::sin(phase * 0.019);
        timestamp_ns += 1'000'000LL;
        const KineticState tick{
            .mid_price = std::exp(log_price),
            .rho_bid = 1.1,
            .rho_ask = 1.0,
            .tr_sigma_lob = 25.0,
            .implied_vol = 0.2,
            .timestamp_ns = timestamp_ns,
        };
        [[maybe_unused]] const auto signal = engine->on_tick(tick);
    }
    track_allocations.store(false, std::memory_order_relaxed);

    const auto observed = allocation_count.load(std::memory_order_relaxed);
    if (observed != 0U) {
        std::cerr << "hot path performed " << observed << " allocations\n";
        return EXIT_FAILURE;
    }

    std::cout << "FMD hot-path allocation smoke test: OK\n";
    return EXIT_SUCCESS;
}

