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
    constexpr std::size_t samples = 512;
    PipelineConfig c{};
    c.initial_cash = {1000000 * money_scale};
    c.tracking.mode = Mode::parent_execution;
    c.tracking.max_child = {4};
    c.parent.source = 8;
    c.capital.enabled = true;
    c.capital.max_short = {10000};
    c.risk = {{10000}, {1000000 * money_scale}, 1};
    c.fee_per_asset = {10};
    c.cost_runtime = {
        true, 901, 1, {0}, {3000000000ULL}, {0}, {.03, .04, .02, .025, .005, .003, {10}}};
    auto core = std::make_unique<SessionEngine>(c);
    std::uint64_t seq{};
    auto emit = [&](Event e) {
        e.sequence = ++seq;
        auto out = core->apply(e);
        if (out.status != Status::ok || out.action_status != Status::ok)
            std::abort();
        return out;
    };
    Event e{};
    e.kind = EventKind::observation;
    e.available = {1000};
    e.observation = {{{1, 1, 1}, 1, {1000}, {1000}, Quality::valid, true},
                     {100 * money_scale},
                     {100 * money_scale},
                     {100000},
                     {100000}};
    emit(e);
    e = {};
    e.kind = EventKind::parent_start;
    e.available = {1001};
    e.parent = {1, 8, {1, 1, 1}, Side::buy, {4000}, {2000000000ULL}, true};
    emit(e);
    std::vector<std::uint64_t> times(samples);
    std::int64_t checksum{};
    counting.store(true, std::memory_order_relaxed);
    for (std::size_t n = 0; n < samples; ++n) {
        const auto t = 2000 + static_cast<std::uint64_t>(n) * 1000;
        const auto id = static_cast<std::uint64_t>(n) + 1;
        auto start = Clock::now();
        e = {};
        e.kind = EventKind::observation;
        e.available = {t};
        e.observation = {{{1, 1, 1}, id + 1, {t}, {t}, Quality::valid, false},
                         {100 * money_scale},
                         {100 * money_scale},
                         {100000},
                         {100000}};
        auto out = emit(e);
        e = {};
        e.kind = EventKind::submit;
        e.available = {t + 1};
        e.order = {id, out.decision.id, {1, 1, 1}, Side::buy, {4}, {t + 1}, 1};
        emit(e);
        e = {};
        e.kind = EventKind::transmitted;
        e.available = {t + 2};
        e.reference = id;
        emit(e);
        e = {};
        e.kind = EventKind::accepted;
        e.available = {t + 3};
        e.exchange = {t + 2};
        e.reference = id;
        emit(e);
        e = {};
        e.kind = EventKind::fill;
        e.available = {t + 4};
        e.fill = {id, id, {1, 1, 1}, {4}, {100 * money_scale}, {40}, {t + 3}, {t + 4}};
        out = emit(e);
        times[n] = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count());
        checksum += out.parent_cost.remaining.value;
    }
    counting.store(false, std::memory_order_relaxed);
    double sum{};
    for (auto t : times)
        sum += static_cast<double>(t);
    std::sort(times.begin(), times.end());
    std::cout << std::setprecision(12) << "{\"source_hash\":\"" << source_hash
              << "\",\"scope\":\"parent SessionEngine; five events per step, costs capital and "
                 "fills; no IO native composition or venue transport\",\"samples\":"
              << samples
              << ",\"events_per_step\":5,\"mean_ns\":" << sum / static_cast<double>(samples)
              << ",\"p50_ns\":" << times[samples / 2] << ",\"p95_ns\":" << times[samples * 95 / 100]
              << ",\"p99_ns\":" << times[samples * 99 / 100] << ",\"max_ns\":" << times.back()
              << ",\"cpp_dynamic_allocations_in_measured_loops\":" << allocations.load()
              << ",\"fills\":" << core->account().fill_count
              << ",\"position\":" << core->account().position.value << ",\"checksum\":" << checksum
              << "}\n";
    return allocations.load() == 0 ? 0 : 7;
}
