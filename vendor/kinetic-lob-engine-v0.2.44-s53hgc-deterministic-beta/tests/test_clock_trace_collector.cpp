#include "kinetic/performance/ClockTraceCollector.h"

#include <array>
#include <cassert>
#include <cstddef>

namespace {

struct DeterministicClock final {
    std::array<std::uint64_t, 4U> timestamps{};
    std::size_t position{};
    bool fail{false};

    kinetic::performance::HostClockRead read(
        kinetic::performance::ClockDomainId domain) noexcept {
        if (fail || domain != kinetic::performance::ClockDomainId::Monotonic ||
            position >= timestamps.size()) {
            return {kinetic::performance::HostClockStatus::SystemError, 0U,
                    5};
        }
        return {kinetic::performance::HostClockStatus::Valid,
                timestamps[position++], 0};
    }
};

}  // namespace

int main() {
    using namespace kinetic::performance;
    DeterministicClock clock{{1'011U, 1'021U, 1'031U, 1'041U}, 0U, false};
    ClockTraceCollector<3U, DeterministicClock> collector(
        ClockDomainId::Monotonic, clock);

    assert(collector.capture(1U, 1'000U).accepted());
    assert(collector.capture(2U, 1'010U).accepted());
    const auto duplicate = collector.capture(2U, 1'020U);
    assert(duplicate.status == ClockTraceCaptureStatus::NonMonotonicSequence);
    assert(duplicate.samples == 2U);
    assert(collector.capture(3U, 1'020U).accepted());
    assert(collector.full());
    assert(collector.capture(4U, 1'030U).status ==
           ClockTraceCaptureStatus::Capacity);
    assert(collector.trace().samples().back().consumer_ts_ns == 1'031U);

    const auto& counters = collector.counters();
    assert(counters.attempts == 5U);
    assert(counters.accepted == 3U);
    assert(counters.sequence_rejections == 1U);
    assert(counters.capacity_rejections == 1U);

    collector.reset();
    assert(collector.trace().size() == 0U);
    assert(collector.counters().attempts == 0U);
    assert(collector.capture(0U, 1U).status ==
           ClockTraceCaptureStatus::InvalidProducerSample);

    DeterministicClock failing{{}, 0U, true};
    ClockTraceCollector<2U, DeterministicClock> rejected(
        ClockDomainId::Monotonic, failing);
    const auto failure = rejected.capture(1U, 100U);
    assert(failure.status == ClockTraceCaptureStatus::ConsumerClockRejected);
    assert(failure.clock_status == HostClockStatus::SystemError);
    assert(rejected.trace().size() == 0U);
    assert(rejected.counters().clock_rejections == 1U);
    return 0;
}
