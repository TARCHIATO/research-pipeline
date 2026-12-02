#pragma once

#include <cstdint>

#if defined(__linux__)
#include <cerrno>
#include <pthread.h>
#include <sched.h>
#endif

namespace kinetic::performance {

enum class AffinityStatus : std::uint8_t {
    Applied = 0,
    Unsupported = 1,
    InvalidCpu = 2,
    SystemError = 3,
};

struct AffinityResult final {
    AffinityStatus status{AffinityStatus::Unsupported};
    int error_code{};
    int cpu{-1};

    [[nodiscard]] bool applied() const noexcept {
        return status == AffinityStatus::Applied;
    }
};

// Explicit opt-in only. The engine never changes affinity or scheduling
// policy on its own, because ownership belongs to the deployment supervisor.
[[nodiscard]] inline AffinityResult pinCurrentThread(const int cpu) noexcept {
    if (cpu < 0) {
        return {AffinityStatus::InvalidCpu, 0, cpu};
    }
#if defined(__linux__)
    if (cpu >= CPU_SETSIZE) {
        return {AffinityStatus::InvalidCpu, 0, cpu};
    }
    cpu_set_t set{};
    CPU_ZERO(&set);
    CPU_SET(cpu, &set);
    const int error = pthread_setaffinity_np(pthread_self(), sizeof(set), &set);
    if (error != 0) {
        return {AffinityStatus::SystemError, error, cpu};
    }
    return {AffinityStatus::Applied, 0, cpu};
#else
    (void)cpu;
    return {AffinityStatus::Unsupported, 0, cpu};
#endif
}

[[nodiscard]] inline int currentCpu() noexcept {
#if defined(__linux__)
    return ::sched_getcpu();
#else
    return -1;
#endif
}

}  // namespace kinetic::performance
