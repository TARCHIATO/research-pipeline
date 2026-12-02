#include "../scenarios/native_fixture.hpp"
#include "research/build.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <memory>
#include <new>
#include <string_view>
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
    try {
        using namespace research;
        using namespace research::qualification;
        using Clock = std::chrono::steady_clock;
        constexpr std::size_t samples = 10'000, warmup = macro_scale_bridge::kWarmupTicks;
        auto source = std::make_unique<NativeFixture>();
        auto native = std::make_unique<NativeComposer<>>(native_composer_config());
        auto cfg = native_core_config();
        cfg.tracking.mode = Mode::parent_execution;
        cfg.parent.source = 8;
        auto core = std::make_unique<SessionEngine>(cfg);
        Event mandate{};
        mandate.sequence = 1;
        mandate.available = {1'000'000'000};
        mandate.kind = EventKind::parent_start;
        mandate.parent = {42, 8, cfg.identity, Side::buy, {9}, {1'000'000'000'000}, false};
        if (core->apply(mandate).status != Status::ok)
            return 1;
        NativeSnapshot<64> snapshot;
        if (!source->snapshot(snapshot) ||
            native->bootstrap(snapshot, source->latest(), {1'000'000'005}) != Status::ok ||
            native->ingest(source->consume(), {1'000'000'005}) != Status::ok)
            return 1;
        const auto emit = [&](const Event& e) { return core->apply(e); };
        std::vector<std::uint64_t> times;
        times.reserve(samples);
        std::uint64_t total{}, checksum{};
        for (std::size_t i = 0; i < warmup + samples; ++i) {
            const auto time = UINT64_C(1'000'000'000) + i * 1'000'000;
            const auto offset = static_cast<std::int64_t>((i / 100) % 5);
            counting.store(i >= warmup, std::memory_order_relaxed);
            const auto begin = Clock::now();
            if (i > 0 &&
                (native->ingest_checked(source->replace(true, 9999 + offset, 1000, {time}),
                                        {time + 5}, *core, emit) != Status::ok ||
                 native->ingest_checked(source->replace(false, 10001 + offset, 100, {time + 1}),
                                        {time + 5}, *core, emit) != Status::ok))
                return 1;
            const auto out = native->publish(*core, emit, {time + 5});
            const auto end = Clock::now();
            counting.store(false, std::memory_order_relaxed);
            if (out.outcome.status != Status::ok ||
                (i >= warmup && !out.outcome.permission.may_increase))
                return 1;
            checksum ^= out.outcome.digest;
            if (i >= warmup) {
                const auto ns = static_cast<std::uint64_t>(
                    std::chrono::duration_cast<std::chrono::nanoseconds>(end - begin).count());
                times.push_back(ns);
                total += ns;
            }
        }
        std::sort(times.begin(), times.end());
        std::cout
            << std::setprecision(12) << "{\n  \"source_hash\":\"" << source_hash
            << "\",\n  \"scope\":\"parent mode: two M1 replacements, four M2 records, density, M3, "
               "variance evidence, M5, observation and control through SessionEngine; no "
               "disk IO\",\n  \"samples\":"
            << samples << ",\n  \"warmup_frames\":" << warmup
            << ",\n  \"mean_ns\":" << static_cast<double>(total) / samples
            << ",\n  \"p50_ns\":" << times[samples / 2]
            << ",\n  \"p95_ns\":" << times[samples * 95 / 100]
            << ",\n  \"p99_ns\":" << times[samples * 99 / 100] << ",\n  \"max_ns\":" << times.back()
            << ",\n  \"cpp_dynamic_allocations_in_measured_loops\":" << allocations.load()
            << ",\n  \"checksum\":" << checksum << "\n}\n";
        return allocations.load() == 0 ? 0 : 1;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
