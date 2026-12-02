#include "../scenarios/forecast_native_fixture.hpp"
#include "research/build.hpp"
#include "research/forecast_publisher.hpp"
#include "research/forecast_study.hpp"
#include "research/session.hpp"
#include "research/sha256.hpp"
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
    const auto c = forecast_native_config();
    auto runtime = std::make_unique<RecordedRuntime>(c);
    auto core = std::make_unique<SessionEngine>(c.account);
    auto owner = std::make_unique<NativeFixture>();
    std::uint64_t sequence{};
    auto apply = [&](SourceInput i) {
        i.sequence = ++sequence;
        return runtime->apply(
            i, [&]() -> const SessionEngine& { return *core; },
            [&](const Event& e) { return core->apply(e); });
    };
    SourceInput i{};
    i.kind = SourceKind::snapshot;
    i.available = {1'000'000'105};
    i.observed = owner->latest();
    if (!owner->snapshot(i.snapshot))
        return 1;
    if (apply(i).source_status != Status::ok)
        return 2;
    constexpr std::size_t samples = 20000;
    std::vector<std::uint64_t> timings(samples);
    std::uint64_t checksum{};
    counting = true;
    for (std::size_t n = 0; n < macro_scale_bridge::kWarmupTicks + samples; ++n) {
        const auto start = Clock::now();
        const auto t = 1'001'000'000 + static_cast<std::uint64_t>(n) * 1'000'000;
        i = {};
        i.kind = SourceKind::batch;
        i.available = {t + 105};
        i.count = 1;
        i.publish = true;
        i.events[0] = n == 0 ? owner->consume() : owner->replace(true, 9999, 900 + n % 100, {t});
        const auto out = apply(i);
        if (out.source_status != Status::ok ||
            runtime->forecast_state()->publication.origin != ForecastOrigin::learned)
            return 3;
        checksum ^= core->digest();
        if (n >= macro_scale_bridge::kWarmupTicks)
            timings[n - macro_scale_bridge::kWarmupTicks] = static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count());
    }
    counting = false;
    std::sort(timings.begin(), timings.end());
    std::cout << "{\"source_hash\":\"" << source_hash << "\",\"samples\":" << samples
              << ",\"warmup\":" << macro_scale_bridge::kWarmupTicks
              << ",\"cpp_dynamic_allocations\":" << allocations.load()
              << ",\"p50_ns\":" << timings[samples / 2]
              << ",\"p99_ns\":" << timings[samples * 99 / 100] << ",\"max_ns\":" << timings.back()
              << ",\"checksum\":" << checksum
              << ",\"scope\":\"M1 synthetic replacement + native M2/M3/M5 + causal Forecast + "
                 "account; excludes WAL and transport\"}\n";
    return allocations == 0 ? 0 : 4;
}
