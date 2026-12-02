#include "../scenarios/native_fixture.hpp"
#include "research/build.hpp"
#include "research/source_journal.hpp"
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
        SourceConfig cfg{native_core_config(), native_composer_config()};
        auto runtime = std::make_unique<RecordedRuntime>(cfg);
        auto core = std::make_unique<SessionEngine>(native_core_config());
        const auto emit = [&](const Event& e) { return core->apply(e); };
        const auto get = [&]() -> const SessionEngine& { return *core; };
        SourceInput input{};
        input.kind = SourceKind::snapshot;
        input.available = {1'000'000'005};
        input.observed = source->latest();
        if (!source->snapshot(input.snapshot) ||
            runtime->apply(input, get, emit).source_status != Status::ok)
            return 1;
        const auto marker = source->consume();
        std::vector<std::uint64_t> times;
        times.reserve(samples);
        std::uint64_t total{}, checksum{};
        for (std::size_t i = 0; i < warmup + samples; ++i) {
            const auto time = UINT64_C(1'000'000'000) + i * 1'000'000;
            const auto offset = static_cast<std::int64_t>((i / 100) % 5);
            counting.store(i >= warmup, std::memory_order_relaxed);
            const auto begin = Clock::now();
            input = {};
            input.kind = SourceKind::batch;
            input.available = {time + 5};
            input.publish = true;
            if (i == 0) {
                input.count = 1;
                input.events[0] = marker;
            } else {
                input.count = 2;
                input.events[0] = source->replace(true, 9999 + offset, 1000, {time});
                input.events[1] = source->replace(false, 10001 + offset, 100, {time + 1});
            }
            const auto encoded = encode_source_input(input);
            const auto decoded =
                encoded ? decode_source_input(encoded.value.view()) : Result<SourceInput>{};
            if (!decoded)
                return 1;
            const auto out = runtime->apply(decoded.value, get, emit);
            const auto end = Clock::now();
            counting.store(false, std::memory_order_relaxed);
            if (out.source_status != Status::ok ||
                (i >= warmup && !core->last_outcome().permission.may_increase))
                return 1;
            checksum ^= core->digest();
            if (i >= warmup) {
                const auto ns = static_cast<std::uint64_t>(
                    std::chrono::duration_cast<std::chrono::nanoseconds>(end - begin).count());
                times.push_back(ns);
                total += ns;
            }
        }
        std::sort(times.begin(), times.end());
        std::cout << std::setprecision(12) << "{\n  \"source_hash\":\"" << source_hash
                  << "\",\n  \"scope\":\"canonical source encode/decode + two M1 replacements, "
                     "four M2 records, density, M3, "
                     "variance evidence, M5, observation and control through SessionEngine; no "
                     "disk IO\",\n  \"samples\":"
                  << samples << ",\n  \"warmup_frames\":" << warmup
                  << ",\n  \"mean_ns\":" << static_cast<double>(total) / samples
                  << ",\n  \"p50_ns\":" << times[samples / 2]
                  << ",\n  \"p95_ns\":" << times[samples * 95 / 100]
                  << ",\n  \"p99_ns\":" << times[samples * 99 / 100]
                  << ",\n  \"max_ns\":" << times.back()
                  << ",\n  \"cpp_dynamic_allocations_in_measured_loops\":" << allocations.load()
                  << ",\n  \"checksum\":" << checksum << "\n}\n";
        return allocations.load() == 0 ? 0 : 1;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
