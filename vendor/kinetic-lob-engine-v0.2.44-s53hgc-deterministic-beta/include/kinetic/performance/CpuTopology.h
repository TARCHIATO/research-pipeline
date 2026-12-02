#pragma once

#include "kinetic/performance/ThreadAffinity.h"

#include <cstdint>
#include <thread>

#if defined(__APPLE__)
#include <sys/sysctl.h>
#endif

#if defined(__linux__)
#include <unistd.h>
#endif

namespace kinetic::performance {

struct CpuTopology final {
    std::uint32_t logical_cpus{1U};
    int current_cpu{-1};
    bool affinity_supported{false};

    [[nodiscard]] bool usable() const noexcept { return logical_cpus > 0U; }
};

// This is deliberately a conservative logical-CPU probe. Package, NUMA and
// SMT sibling topology belong to the deployment supervisor and are not
// inferred here from platform-specific heuristics.
[[nodiscard]] inline CpuTopology discoverCpuTopology() noexcept {
    std::uint32_t logical_cpus =
        static_cast<std::uint32_t>(std::thread::hardware_concurrency());

#if defined(__linux__)
    const long online = ::sysconf(_SC_NPROCESSORS_ONLN);
    if (online > 0L) {
        logical_cpus = static_cast<std::uint32_t>(online);
    }
#elif defined(__APPLE__)
    std::uint32_t apple_cpus = 0U;
    std::size_t byte_count = sizeof(apple_cpus);
    if (::sysctlbyname("hw.logicalcpu", &apple_cpus, &byte_count, nullptr,
                       0U) == 0 &&
        apple_cpus > 0U) {
        logical_cpus = apple_cpus;
    }
#endif

    if (logical_cpus == 0U) {
        logical_cpus = 1U;
    }
#if defined(__linux__)
    constexpr bool supported = true;
#else
    constexpr bool supported = false;
#endif
    return {logical_cpus, currentCpu(), supported};
}

}  // namespace kinetic::performance
