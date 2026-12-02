#include "research/build.hpp"
#include "research/simulation.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <memory>
#include <new>
#include <vector>
namespace {
std::atomic<std::uint64_t> allocations{0};
std::atomic<bool> counting{false};
void count() noexcept {
    if (counting.load(std::memory_order_relaxed))
        allocations.fetch_add(1, std::memory_order_relaxed);
}
void* allocate(std::size_t n) {
    count();
    if (void* p = std::malloc(n == 0 ? 1 : n))
        return p;
    throw std::bad_alloc();
}
void* aligned_allocate(std::size_t n, std::size_t alignment) {
    count();
    void* out = nullptr;
    if (posix_memalign(&out, alignment, n == 0 ? 1 : n) != 0)
        throw std::bad_alloc();
    return out;
}
} // namespace
void* operator new(std::size_t n) {
    return allocate(n);
}
void* operator new[](std::size_t n) {
    return allocate(n);
}
void operator delete(void* p) noexcept {
    std::free(p);
}
void operator delete[](void* p) noexcept {
    std::free(p);
}
void operator delete(void* p, std::size_t) noexcept {
    std::free(p);
}
void operator delete[](void* p, std::size_t) noexcept {
    std::free(p);
}
void* operator new(std::size_t n, std::align_val_t a) {
    return aligned_allocate(n, static_cast<std::size_t>(a));
}
void* operator new[](std::size_t n, std::align_val_t a) {
    return aligned_allocate(n, static_cast<std::size_t>(a));
}
void operator delete(void* p, std::align_val_t) noexcept {
    std::free(p);
}
void operator delete[](void* p, std::align_val_t) noexcept {
    std::free(p);
}
void operator delete(void* p, std::size_t, std::align_val_t) noexcept {
    std::free(p);
}
void operator delete[](void* p, std::size_t, std::align_val_t) noexcept {
    std::free(p);
}
int main() {
    using namespace research;
    using Clock = std::chrono::steady_clock;
    constexpr std::size_t batches = 50, per_batch = 2000;
    std::vector<std::uint64_t> durations;
    durations.reserve(batches * per_batch);
    std::uint64_t checksum = 0, total_fills = 0, total_ns = 0;
    PipelineConfig config{};
    config.forecast.imbalance_coefficient = .05;
    for (std::size_t batch = 0; batch < batches; ++batch) {
        auto pipeline = std::make_unique<Pipeline>(config); // cold allocation
        SyntheticMarket market(
            {static_cast<std::uint64_t>(batch + 7), Scenario::no_alpha, {100'000'000}});
        for (unsigned warm = 0; warm < 100; ++warm) {
            const auto o = market.next();
            if (!o)
                return 2;
            const auto s = pipeline->on_observation(o.value);
            checksum ^= s.digest;
        }
        counting.store(true, std::memory_order_relaxed);
        for (std::size_t n = 0; n < per_batch; ++n) {
            const auto o = market.next();
            if (!o)
                return 2;
            const auto start = Clock::now();
            const auto s = pipeline->on_observation(o.value);
            const auto end = Clock::now();
            const auto ns = static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count());
            durations.push_back(ns);
            total_ns += ns;
            checksum ^= s.digest;
            if (pipeline->terminal_fault() != Status::ok)
                return 3;
        }
        counting.store(false, std::memory_order_relaxed);
        total_fills += pipeline->account().fill_count;
    }
    std::sort(durations.begin(), durations.end());
    const auto percentile = [&](std::size_t numerator) {
        return durations[(durations.size() - 1) * numerator / 100];
    };
    const auto dynamic_allocations = allocations.load();
    std::cout << std::setprecision(12) << "{\n  \"source_hash\": \"" << source_hash
              << "\",\n  \"compiler\": \"" << compiler_id << "\",\n  \"build_type\": \""
              << build_type << "\",\n  \"samples\": " << durations.size()
              << ",\n  \"warmup_per_batch\": 100,\n  \"mean_ns\": "
              << static_cast<double>(total_ns) / static_cast<double>(durations.size())
              << ",\n  \"p50_ns\": " << percentile(50) << ",\n  \"p95_ns\": " << percentile(95)
              << ",\n  \"p99_ns\": " << percentile(99) << ",\n  \"max_ns\": " << durations.back()
              << ",\n  \"cpp_dynamic_allocations_in_measured_loops\": " << dynamic_allocations
              << ",\n  \"fills_including_warmup\": " << total_fills
              << ",\n  \"checksum\": " << checksum << "\n}\n";
    return dynamic_allocations == 0 ? 0 : 1;
}
