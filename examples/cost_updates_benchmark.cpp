#include "../scenarios/cost_update_fixture.hpp"
#include "research/build.hpp"
#include "research/session.hpp"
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
    using namespace research::qualification;
    using Clock = std::chrono::steady_clock;
    constexpr std::size_t samples = 512;
    auto cfg = updating_cost_config();
    auto core = std::make_unique<SessionEngine>(cfg);
    std::vector<double> elapsed;
    elapsed.reserve(samples);
    std::uint64_t checksum{};
    counting.store(true);
    for (std::uint64_t n = 0; n < samples; ++n) {
        Event e{};
        e.kind = EventKind::cost_update;
        e.sequence = n + 1;
        e.available = {1000 + n};
        e.cost_update = replacement(cfg, n + 1, e.available, {1000000});
        const auto begin = Clock::now();
        const auto o = core->apply(e);
        const auto end = Clock::now();
        if (o.status != Status::ok || o.cost_version != n + 2)
            std::abort();
        elapsed.push_back(std::chrono::duration<double, std::nano>(end - begin).count());
        checksum += o.cost_version;
    }
    counting.store(false);
    const auto count_alloc = allocations.load();
    std::sort(elapsed.begin(), elapsed.end());
    double total{};
    for (auto x : elapsed)
        total += x;
    std::cout << std::setprecision(12) << "{\"source_hash\":\"" << source_hash
              << "\",\"samples\":" << samples << ",\"mean_ns\":" << total / samples
              << ",\"p50_ns\":" << elapsed[samples / 2]
              << ",\"p95_ns\":" << elapsed[samples * 95 / 100]
              << ",\"p99_ns\":" << elapsed[samples * 99 / 100] << ",\"max_ns\":" << elapsed.back()
              << ",\"cpp_dynamic_allocations_in_measured_loops\":" << count_alloc
              << ",\"version\":" << core->cost_runtime().version << ",\"checksum\":" << checksum
              << "}\n";
    return count_alloc == 0 ? 0 : 1;
}
