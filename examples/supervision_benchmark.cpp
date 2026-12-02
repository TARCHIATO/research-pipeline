#include "research/build.hpp"
#include "research/wakeup.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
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
    PipelineConfig config{};
    config.forecast.imbalance_coefficient = .1;
    config.forecast.ttl = {25'000};
    config.supervision = {{50'000}, {75'000}};
    auto core = std::make_unique<SessionEngine>(config);
    Event initial{};
    initial.sequence = 1;
    initial.available = {1};
    initial.kind = EventKind::observation;
    initial.observation = {{config.identity, 1, {1}, {1}, Quality::valid, true},
                           {99'995'000},
                           {100'005'000},
                           {1000},
                           {100}};
    if (core->apply(initial).status != Status::ok)
        return 1;
    initial = {};
    initial.sequence = 2;
    initial.available = {2};
    initial.kind = EventKind::submit;
    initial.order = {1, 1, config.identity, Side::buy, {1}, {2}};
    if (core->apply(initial).status != Status::ok)
        return 1;
    WakeupPump pump({0}, {2}, {1000});
    ClockCalibration calibration{1, 1, 1, 0, {0}, {0}, {UINT64_MAX}, true};
    ClockPolicy policy{{1000}, {1000}, {0}, true};
    constexpr std::uint64_t count = 100000;
    std::vector<std::uint64_t> times(count);
    std::uint64_t checksum{};
    counting.store(true, std::memory_order_relaxed);
    for (std::uint64_t i = 0; i < count; ++i) {
        const auto before = std::chrono::steady_clock::now();
        const auto assessment = assess_clocks({1, 1, {i}, {i}, {i}}, calibration, policy);
        const auto w = pump.poll({i}, *core, [&](Time now) {
            Event e{};
            e.sequence = core->sequence() + 1;
            e.available = now;
            (void)core->apply(e);
        });
        const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                 std::chrono::steady_clock::now() - before)
                                 .count();
        times[i] = static_cast<std::uint64_t>(elapsed);
        checksum += static_cast<unsigned>(assessment.status) + w.now.value;
    }
    counting.store(false, std::memory_order_relaxed);
    if (core->cancel(1) == nullptr)
        return 2;
    double sum{};
    for (const auto n : times)
        sum += static_cast<double>(n);
    std::sort(times.begin(), times.end());
    std::cout << "{\n  \"source_hash\":\"" << source_hash
              << "\",\n  \"scope\":\"clock assessment + next deadline + monotonic poll on "
                 "initialized account; "
                 "heartbeat1000ns; target/quote expiry and local cancel; no IO\",\n  \"samples\":"
              << count << ",\n  \"mean_ns\":" << sum / static_cast<double>(count)
              << ",\n  \"p50_ns\":" << times[count / 2]
              << ",\n  \"p95_ns\":" << times[count * 95 / 100]
              << ",\n  \"p99_ns\":" << times[count * 99 / 100] << ",\n  \"max_ns\":" << times.back()
              << ",\n  \"cpp_dynamic_allocations_in_measured_loops\":" << allocations.load()
              << ",\n  \"checksum\":" << checksum << "\n}\n";
}
