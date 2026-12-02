#pragma once

#include "kinetic/performance/ClockDomain.h"

#include <cstdint>

namespace kinetic::performance {

enum class HostClockStatus : std::uint8_t {
    Valid = 0,
    UnsupportedDomain = 1,
    SystemError = 2,
    InvalidValue = 3,
};

struct HostClockRead final {
    HostClockStatus status{HostClockStatus::UnsupportedDomain};
    std::uint64_t timestamp_ns{};
    int system_error{};

    [[nodiscard]] bool valid() const noexcept {
        return status == HostClockStatus::Valid;
    }
};

struct HostClockCapabilities final {
    bool monotonic{false};
    bool monotonic_raw{false};
    bool tsc{false};
    bool wall{false};

    [[nodiscard]] bool supports(const ClockDomainId domain) const noexcept;
};

[[nodiscard]] HostClockCapabilities queryHostClockCapabilities() noexcept;

[[nodiscard]] bool timespecToNanoseconds(
    std::int64_t seconds, std::int64_t nanoseconds,
    std::uint64_t& output_ns) noexcept;

[[nodiscard]] HostClockRead readHostClock(
    ClockDomainId domain) noexcept;

struct HostClockReader final {
    [[nodiscard]] HostClockRead read(const ClockDomainId domain) const noexcept {
        return readHostClock(domain);
    }
};

}  // namespace kinetic::performance
