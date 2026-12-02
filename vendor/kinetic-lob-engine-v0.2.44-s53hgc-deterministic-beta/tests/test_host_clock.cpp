#include "kinetic/performance/HostClock.h"

#include <cassert>
#include <cstdint>
#include <limits>

int main() {
    using namespace kinetic::performance;
    std::uint64_t converted = 0U;
    assert(timespecToNanoseconds(2, 17, converted));
    assert(converted == 2'000'000'017U);
    assert(!timespecToNanoseconds(-1, 0, converted));
    assert(!timespecToNanoseconds(0, -1, converted));
    assert(!timespecToNanoseconds(0, 1'000'000'000, converted));
    assert(!timespecToNanoseconds(
        static_cast<std::int64_t>(
            std::numeric_limits<std::uint64_t>::max() / 1'000'000'000U + 1U),
        0, converted));

    const HostClockCapabilities capabilities = queryHostClockCapabilities();
    assert(!capabilities.supports(ClockDomainId::Unknown));
    assert(!capabilities.supports(ClockDomainId::Tsc));
    assert(capabilities.supports(ClockDomainId::Monotonic));

    const HostClockRead first = readHostClock(ClockDomainId::Monotonic);
    const HostClockRead second = readHostClock(ClockDomainId::Monotonic);
    assert(first.valid());
    assert(second.valid());
    assert(second.timestamp_ns >= first.timestamp_ns);
    assert(!readHostClock(ClockDomainId::Unknown).valid());
    assert(readHostClock(ClockDomainId::Tsc).status ==
           HostClockStatus::UnsupportedDomain);
    return 0;
}
