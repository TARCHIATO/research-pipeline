#ifndef UTILS_RDTSC_H
#define UTILS_RDTSC_H

#include <chrono>
#include <cstdint>
#include <thread>

#if defined(__x86_64__) || defined(_M_X64)
#include <x86intrin.h>
#endif

namespace util {

// Minimal wrapper around ordered TSC reads with portable fallback timing.
class RdtscClock {
public:
    // Serialize before reading the TSC to avoid speculative reordering.
    static inline uint64_t start() noexcept {
#if defined(__x86_64__) || defined(_M_X64)
        _mm_lfence();
        return __rdtsc();
#else
        return now_ns();
#endif
    }

    // RDTSCP provides a partially serialized timestamp after the measured region.
    static inline uint64_t stop() noexcept {
#if defined(__x86_64__) || defined(_M_X64)
        unsigned aux = 0;
        const uint64_t value = __rdtscp(&aux);
        _mm_lfence();
        return value;
#else
        return now_ns();
#endif
    }

    // Lazily computes the TSC frequency once per process.
    static double cycles_per_ns() noexcept {
        static const double value = calibrate();
        return value;
    }

    // Converts raw TSC cycles into nanoseconds using the cached calibration.
    static double cycles_to_ns(uint64_t cycles) noexcept {
        return static_cast<double>(cycles) / cycles_per_ns();
    }

private:
    // Portable monotonic timestamp used on non-x86 platforms.
    static uint64_t now_ns() noexcept {
        return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
    }

    // Estimates TSC frequency against the steady clock.
    static double calibrate() noexcept {
        const auto wall_start = std::chrono::steady_clock::now();
        const uint64_t tsc_start = start();
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        const uint64_t tsc_end = stop();
        const auto wall_end = std::chrono::steady_clock::now();

        const double ns = static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(
            wall_end - wall_start).count());
        const double cycles = static_cast<double>(tsc_end - tsc_start);

        return ns > 0.0 && cycles > 0.0 ? cycles / ns : 1.0;
    }
};

} // namespace util

#endif