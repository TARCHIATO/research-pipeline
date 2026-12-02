#include "../scenarios/data_fixture.hpp"
#include "research/build.hpp"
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
    using namespace research::data;
    using Clock = std::chrono::steady_clock;
    constexpr std::size_t samples = 100000;
    qualification::Fixture fixture;
    fixture.build();
    FeatureEngine engine(fixture.features);
    auto quote = fixture.quotes.front();
    if (!engine.observe(quote, quote.stamp.available))
        return 1;
    std::vector<std::uint64_t> timings(samples);
    std::int64_t checksum{};
    counting.store(true, std::memory_order_relaxed);
    for (std::size_t i = 0; i < samples; ++i) {
        ++quote.stamp.sequence;
        ++quote.stamp.available.value;
        quote.stamp.full_snapshot = false;
        quote.bid_size.value = 100 + static_cast<std::int64_t>(i % 97);
        const auto start = Clock::now();
        const auto f = engine.observe(quote, quote.stamp.available);
        if (!f)
            return 2;
        const auto x = feature_vector(f.value);
        if (!x)
            return 3;
        checksum += f.value.ofi_event.value + f.value.spread_ticks.value;
        timings[i] = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count());
    }
    const auto batch_start = Clock::now();
    constexpr std::size_t batches = 100;
    for (std::size_t i = 0; i < batches; ++i) {
        const auto r = make_labels(fixture.quotes, fixture.requests, fixture.labels, fixture.cutoff,
                                   fixture.workspace, fixture.rows);
        if (!r)
            return 4;
        checksum += fixture.rows.front().mid_change_twice;
    }
    const auto batch_ns =
        std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - batch_start).count();
    counting.store(false, std::memory_order_relaxed);
    double sum{};
    for (const auto t : timings)
        sum += static_cast<double>(t);
    std::sort(timings.begin(), timings.end());
    std::cout << std::setprecision(12) << "{\n  \"source_hash\":\"" << source_hash
              << "\",\n  \"samples\":" << samples
              << ",\n  \"scope\":\"BBO feature update plus vector; separate label batch, "
                 "caller-owned buffers; no native engines, WAL or transport\""
              << ",\n  \"mean_ns\":" << sum / static_cast<double>(samples)
              << ",\n  \"p50_ns\":" << timings[samples / 2]
              << ",\n  \"p95_ns\":" << timings[samples * 95 / 100]
              << ",\n  \"p99_ns\":" << timings[samples * 99 / 100]
              << ",\n  \"max_ns\":" << timings.back() << ",\n  \"label_batches\":" << batches
              << ",\n  \"labels_per_batch\":" << fixture.rows.size() << ",\n  \"label_ns_per_row\":"
              << static_cast<double>(batch_ns) / static_cast<double>(batches * fixture.rows.size())
              << ",\n  \"cpp_dynamic_allocations_in_measured_loops\":" << allocations.load()
              << ",\n  \"checksum\":" << checksum << "\n}\n";
    return allocations.load() == 0 ? 0 : 5;
}
