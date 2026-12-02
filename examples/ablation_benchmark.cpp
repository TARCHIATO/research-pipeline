#include "research/ablation.hpp"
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
    using Clock = std::chrono::steady_clock;
    ablation::Config c{};
    c.points = 512;
    ablation::Runner r(c);
    const auto quotes = ablation::market(ablation::Family::informative, 712345, 512);
    std::vector<double> elapsed;
    elapsed.reserve(512);
    ablation::Row row{};
    counting.store(true);
    for (auto q : quotes) {
        const auto begin = Clock::now();
        row = r.step(q);
        const auto end = Clock::now();
        elapsed.push_back(std::chrono::duration<double, std::nano>(end - begin).count());
    }
    counting.store(false);
    auto summary = r.summary(row);
    double total{};
    for (auto v : elapsed)
        total += v;
    std::sort(elapsed.begin(), elapsed.end());
    std::cout << std::setprecision(12) << "{\"source_hash\":\"" << source_hash
              << "\",\"samples\":512,\"mean_ns\":" << total / 512 << ",\"p50_ns\":" << elapsed[256]
              << ",\"p95_ns\":" << elapsed[486] << ",\"p99_ns\":" << elapsed[506]
              << ",\"max_ns\":" << elapsed.back()
              << ",\"cpp_dynamic_allocations_in_measured_loops\":" << allocations.load()
              << ",\"fills\":" << summary.fills << ",\"pnl\":" << summary.pnl.value << "}\n";
    return allocations.load() == 0 && summary.fills > 0 ? 0 : 1;
}
