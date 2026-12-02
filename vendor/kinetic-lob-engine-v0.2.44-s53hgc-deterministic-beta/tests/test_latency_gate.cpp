#include "kinetic/performance/LatencyGate.h"

#include <cassert>

int main() {
    kinetic::performance::FixedLatencyHistogram<128U> histogram(10U);
    for (int sample = 0; sample < 98; ++sample) {
        histogram.record(1U);
    }
    histogram.record(1000U);
    histogram.record(1000U);

    kinetic::performance::LatencyBudget budget{};
    budget.minimum_samples = 100U;
    budget.p50_max_ns = 10U;
    budget.p99_max_ns = 1000U;
    budget.p999_max_ns = 1000U;
    const auto accepted =
        kinetic::performance::evaluateLatencyGate(histogram, budget);
    assert(accepted.accepted);
    assert(accepted.samples == 100U);
    assert(accepted.p50_ns == 0U);
    assert(accepted.p99_ns == 1000U);
    assert(accepted.p999_ns == 1000U);

    budget.p99_max_ns = 500U;
    const auto rejected =
        kinetic::performance::evaluateLatencyGate(histogram, budget);
    assert(!rejected.accepted);
    assert(rejected.enough_samples && rejected.p50_ok);
    assert(!rejected.p99_ok);

    budget.p99_max_ns = 1000U;
    budget.minimum_samples = 101U;
    const auto insufficient =
        kinetic::performance::evaluateLatencyGate(histogram, budget);
    assert(!insufficient.accepted);
    assert(!insufficient.enough_samples);
    return 0;
}
