#include "research/build.hpp"
#include "research/economic_study.hpp"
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
    using Clock = std::chrono::steady_clock;
    auto tc = economic::training_config({1000000}, {200000});
    std::vector<data::LabelRow> economic_rows;
    for (std::size_t i = 0; i < study::train_seeds.size(); ++i) {
        auto trajectory =
            economic::trajectory(study::Family::persistent_signal, study::train_seeds[i],
                                 study::Cohort::train, i, 1024, {1000000}, {200000});
        economic_rows.insert(economic_rows.end(), trajectory.rows.begin(), trajectory.rows.end());
    }
    auto model = learning::fit(economic_rows, tc);
    if (!model)
        return 2;
    constexpr std::size_t samples = 4096;
    auto trajectory =
        economic::trajectory(study::Family::persistent_signal, study::validation_seeds[0],
                             study::Cohort::validation, 0, samples, {1000000}, {200000});
    economic::Runner runner(learning::encode_model(model.value),
                            {{200000}, {1000000}, {10}, economic::Policy::learned, samples});
    std::vector<std::uint64_t> timings(samples);
    economic::Row last{};
    std::int64_t checksum{};
    counting.store(true, std::memory_order_relaxed);
    for (std::size_t i = 0; i < samples; ++i) {
        const auto start = Clock::now();
        last = runner.step(trajectory.quotes[i]);
        timings[i] = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count());
        checksum += last.account.position.value;
    }
    counting.store(false, std::memory_order_relaxed);
    const auto result = runner.summary(last);
    if (result.fills == 0)
        return 8;
    double sum{};
    for (auto n : timings)
        sum += static_cast<double>(n);
    std::sort(timings.begin(), timings.end());
    std::cout << std::setprecision(12) << "{\n  \"source_hash\":\"" << source_hash
              << "\",\n  \"scope\":\"economic Runner, fills, cancellations, C01/C02 and capital; "
                 "no fitting, WAL fsync, native engines or transport\""
              << ",\n  \"samples\":" << samples
              << ",\n  \"mean_ns\":" << sum / static_cast<double>(samples)
              << ",\n  \"p50_ns\":" << timings[samples / 2]
              << ",\n  \"p95_ns\":" << timings[samples * 95 / 100]
              << ",\n  \"p99_ns\":" << timings[samples * 99 / 100]
              << ",\n  \"max_ns\":" << timings.back()
              << ",\n  \"cpp_dynamic_allocations_in_measured_loops\":" << allocations.load()
              << ",\n  \"fills\":" << result.fills << ",\n  \"checksum\":" << checksum << "\n}\n";
    return allocations.load() == 0 ? 0 : 7;
}
