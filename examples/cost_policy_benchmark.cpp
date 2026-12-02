#include "research/build.hpp"
#include "research/cost_policy.hpp"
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
    constexpr std::size_t samples = 20000;
    std::vector<std::uint64_t> timings(samples);
    Observation o{{{1, 1, 1}, 1, {1000}, {1000}, Quality::valid, true},
                  {100000000},
                  {100000200},
                  {160},
                  {40}};
    Forecast f{o.stamp, {1000}, {1100}, {1000000000}, .1, .03, .01, 1};
    CostPolicyConfig c{};
    c.target = {.02, .5, {50}};
    c.risk = {{50}, {100000 * money_scale}, .1};
    c.tracking.max_child = {4};
    c.costs = {.003, .007, .002, .006, .005, .003, {10}};
    const Permission p{OperationalState::normal, Status::ok, true, true};
    Account a{};
    std::int64_t checksum{};
    counting.store(true, std::memory_order_relaxed);
    for (std::size_t i = 0; i < samples; ++i) {
        f.mean_change = static_cast<double>(static_cast<int>(i % 25) - 12) * .017;
        a.position = {static_cast<std::int64_t>(i % 19) - 9};
        a.pending_buy = {i % 3 == 0 ? 2 : 0};
        a.pending_sell = {i % 4 == 0 ? 1 : 0};
        const auto start = Clock::now();
        const auto d = cost_decision(a, f, o, {1000}, p, c);
        timings[i] = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count());
        if (d.status != Status::ok)
            return 3;
        checksum += d.policy.target.value + d.action.delta.value + (d.action.cancel_buys ? 1 : 0) +
                    (d.action.cancel_sells ? 2 : 0);
    }
    counting.store(false, std::memory_order_relaxed);
    double sum{};
    for (auto t : timings)
        sum += static_cast<double>(t);
    std::sort(timings.begin(), timings.end());
    std::cout << std::setprecision(12) << "{\"source_hash\":\"" << source_hash
              << "\",\"scope\":\"cost_decision including projections and commitment guard; no "
                 "SessionEngine integration, IO or venue\",\"samples\":"
              << samples << ",\"mean_ns\":" << sum / static_cast<double>(samples)
              << ",\"p50_ns\":" << timings[samples / 2]
              << ",\"p95_ns\":" << timings[samples * 95 / 100]
              << ",\"p99_ns\":" << timings[samples * 99 / 100] << ",\"max_ns\":" << timings.back()
              << ",\"cpp_dynamic_allocations_in_measured_loops\":" << allocations.load()
              << ",\"checksum\":" << checksum << "}\n";
    return allocations.load() == 0 ? 0 : 7;
}
