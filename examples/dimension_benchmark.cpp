#include "research/build.hpp"
#include "research/legacy_dimensions.hpp"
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
int main(int argc, char** argv) {
    if (argc > 2 || (argc == 2 && std::string_view(argv[1]) != "--verified"))
        return 2;
    const bool verified = argc == 2;
    using namespace research;
    using namespace research::dimensional;
    using Clock = std::chrono::steady_clock;
    constexpr std::size_t samples = 100'000, warmup = 1000;
    const NativeUnitContract contract{1,
                                      4,
                                      {1, 1, 1},
                                      {10'000},
                                      {100},
                                      256,
                                      {5'896'800},
                                      {10},
                                      {1000},
                                      true,
                                      StressConvention::dimensionless_diagnostic};
    const NativeDimensionBridge bridge(contract);
    const kinetic_hjb::EngineConfig config{.eta_0 = 2,
                                           .alpha = .3,
                                           .risk_aversion = .01,
                                           .time_horizon_seconds = 10,
                                           .terminal_penalty = .5,
                                           .rho_min = .1,
                                           .eta_min = .0001,
                                           .eta_max = 100,
                                           .max_state_age_ns = 1000};
    DimensionedM5<> m5(contract, config);
    kinetic::features::FeatureSnapshot features{};
    features.bid_depth = 5;
    features.ask_depth = 3;
    features.valid = true;
    std::vector<std::uint64_t> times;
    times.reserve(samples);
    std::uint64_t total{};
    double checksum{};
    for (std::size_t i = 0; i < samples + warmup; ++i) {
        const Time observation{1'000'000'000 + i};
        const Time now{observation.value + 5};
        const Stamp stamp{{1, 1, 1}, i + 1, observation, now, Quality::valid, i == 0};
        const macro_scale_bridge::MacroSignal signal{
            .timestamp_ns = static_cast<std::int64_t>(observation.value),
            .tau_star_ms = 128,
            .sigma_realized = .2 + .0001 * static_cast<double>(i % 100),
            .status = macro_scale_bridge::EngineStatus::READY};
        const bool measure = i >= warmup;
        counting.store(measure, std::memory_order_relaxed);
        const auto start = Clock::now();
        const auto input = bridge.micro(features, stamp, {100 * money_scale}, {0}, {.2}, now);
        if (!input)
            return 1;
        const VarianceWindowEvidence evidence{1,
                                              {observation.value - 128'000'000},
                                              observation,
                                              128,
                                              signal.sigma_realized * signal.sigma_realized * .128 /
                                                  contract.year.value};
        const VarianceWindowPolicy policy{{1'000'000}, 2, 1e-8};
        const auto update =
            verified ? m5.update_verified(signal, input.value, contract.year, evidence, policy, now)
                           .status
                     : m5.update(signal, input.value, contract.year, now).status;
        const auto rate = m5.rate(13, 1.234, now);
        const auto end = Clock::now();
        counting.store(false, std::memory_order_relaxed);
        if (update != Status::ok || !rate)
            return 1;
        checksum += rate.value.optimal_rate;
        if (measure) {
            const auto ns = static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count());
            times.push_back(ns);
            total += ns;
        }
    }
    std::sort(times.begin(), times.end());
    std::cout << std::setprecision(12) << "{\n  \"source_hash\":\"" << source_hash << "\",\n"
              << "  \"scope\":\"micro conversion + macro conversion + native M5 update and rate; "
                 "no M2/M3 computation or disk IO\",\n"
              << "  \"verified_window\":" << (verified ? "true" : "false") << ",\n"
              << "  \"samples\":" << samples
              << ",\n  \"mean_ns\":" << static_cast<double>(total) / static_cast<double>(samples)
              << ",\n  \"p50_ns\":" << times[samples / 2]
              << ",\n  \"p95_ns\":" << times[samples * 95 / 100]
              << ",\n  \"p99_ns\":" << times[samples * 99 / 100]
              << ",\n  \"max_ns\":" << times.back()
              << ",\n  \"cpp_dynamic_allocations_in_measured_loops\":" << allocations.load()
              << ",\n  \"checksum\":" << checksum << "\n}\n";
    return allocations.load() == 0 ? 0 : 1;
}
