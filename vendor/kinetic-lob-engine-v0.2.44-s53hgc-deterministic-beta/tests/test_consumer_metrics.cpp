#include "kinetic/performance/ConsumerMetrics.h"

#include <cassert>

int main() {
    kinetic::performance::ConsumerMetrics<8U> metrics(10U);
    kinetic::ipc::ConsumerPollResult active{};
    active.progress = true;
    active.control_records = 1U;
    active.data_records = 3U;
    active.applied_records = 2U;
    active.rejected_records = 1U;
    metrics.observe(active, 21U);

    kinetic::ipc::ConsumerPollResult idle{};
    metrics.observe(idle, 4U);
    const auto result = metrics.snapshot();
    assert(result.polls == 2U);
    assert(result.idle_polls == 1U);
    assert(result.control_records == 1U);
    assert(result.data_records == 3U);
    assert(result.applied_records == 2U);
    assert(result.rejected_records == 1U);
    assert(result.latency_samples == 2U);
    assert(result.latency_p50_ns == 0U);
    assert(result.latency_p99_ns == 0U);
    return 0;
}
