#include "kinetic/performance/HostClock.h"

#include <cerrno>
#include <ctime>
#include <limits>

namespace kinetic::performance {

bool HostClockCapabilities::supports(const ClockDomainId domain) const noexcept {
    switch (domain) {
        case ClockDomainId::Monotonic:
            return monotonic;
        case ClockDomainId::MonotonicRaw:
            return monotonic_raw;
        case ClockDomainId::Tsc:
            return tsc;
        case ClockDomainId::Wall:
            return wall;
        case ClockDomainId::Unknown:
            return false;
    }
    return false;
}

HostClockCapabilities queryHostClockCapabilities() noexcept {
    HostClockCapabilities capabilities{};
#if defined(CLOCK_MONOTONIC)
    capabilities.monotonic = true;
#endif
#if defined(CLOCK_MONOTONIC_RAW)
    capabilities.monotonic_raw = true;
#endif
    // A TSC reading is deliberately unavailable until invariant-TSC and
    // frequency-scaling validation are implemented for each target CPU.
    capabilities.tsc = false;
#if defined(CLOCK_REALTIME)
    capabilities.wall = true;
#endif
    return capabilities;
}

bool timespecToNanoseconds(const std::int64_t seconds,
                           const std::int64_t nanoseconds,
                           std::uint64_t& output_ns) noexcept {
    constexpr std::uint64_t kNanosecondsPerSecond = 1'000'000'000U;
    if (seconds < 0 || nanoseconds < 0 ||
        nanoseconds >= static_cast<std::int64_t>(kNanosecondsPerSecond)) {
        return false;
    }
    const auto unsigned_seconds = static_cast<std::uint64_t>(seconds);
    if (unsigned_seconds >
        (std::numeric_limits<std::uint64_t>::max() -
         static_cast<std::uint64_t>(nanoseconds)) /
            kNanosecondsPerSecond) {
        return false;
    }
    output_ns = unsigned_seconds * kNanosecondsPerSecond +
                static_cast<std::uint64_t>(nanoseconds);
    return output_ns != 0U;
}

HostClockRead readHostClock(const ClockDomainId domain) noexcept {
    clockid_t clock_id{};
    switch (domain) {
        case ClockDomainId::Monotonic:
#if defined(CLOCK_MONOTONIC)
            clock_id = CLOCK_MONOTONIC;
            break;
#else
            return {};
#endif
        case ClockDomainId::MonotonicRaw:
#if defined(CLOCK_MONOTONIC_RAW)
            clock_id = CLOCK_MONOTONIC_RAW;
            break;
#else
            return {};
#endif
        case ClockDomainId::Wall:
#if defined(CLOCK_REALTIME)
            clock_id = CLOCK_REALTIME;
            break;
#else
            return {};
#endif
        case ClockDomainId::Tsc:
        case ClockDomainId::Unknown:
            return {};
    }

    timespec value{};
    errno = 0;
    if (::clock_gettime(clock_id, &value) != 0) {
        return {HostClockStatus::SystemError, 0U, errno};
    }
    std::uint64_t timestamp_ns = 0U;
    if (!timespecToNanoseconds(static_cast<std::int64_t>(value.tv_sec),
                               static_cast<std::int64_t>(value.tv_nsec),
                               timestamp_ns)) {
        return {HostClockStatus::InvalidValue, 0U, 0};
    }
    return {HostClockStatus::Valid, timestamp_ns, 0};
}

}  // namespace kinetic::performance
