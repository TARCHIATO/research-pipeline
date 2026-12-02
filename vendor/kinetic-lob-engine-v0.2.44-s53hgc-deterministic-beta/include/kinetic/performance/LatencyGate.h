#pragma once

#include "kinetic/performance/FixedLatencyHistogram.h"

#include <cstddef>
#include <cstdint>

namespace kinetic::performance {

struct LatencyBudget final {
    std::uint64_t minimum_samples{1000U};
    std::uint64_t p50_max_ns{};
    std::uint64_t p99_max_ns{};
    std::uint64_t p999_max_ns{};
};

struct LatencyGateResult final {
    bool accepted{false};
    bool enough_samples{false};
    bool p50_ok{false};
    bool p99_ok{false};
    bool p999_ok{false};
    std::uint64_t samples{};
    std::uint64_t p50_ns{};
    std::uint64_t p99_ns{};
    std::uint64_t p999_ns{};
};

template <std::size_t BucketCount>
[[nodiscard]] LatencyGateResult evaluateLatencyGate(
    const FixedLatencyHistogram<BucketCount>& histogram,
    const LatencyBudget& budget) noexcept {
    LatencyGateResult result{};
    result.samples = histogram.count();
    result.p50_ns = histogram.percentile(0.50);
    result.p99_ns = histogram.percentile(0.99);
    result.p999_ns = histogram.percentile(0.999);
    result.enough_samples = result.samples >= budget.minimum_samples;
    result.p50_ok = result.p50_ns <= budget.p50_max_ns;
    result.p99_ok = result.p99_ns <= budget.p99_max_ns;
    result.p999_ok = result.p999_ns <= budget.p999_max_ns;
    result.accepted = result.enough_samples && result.p50_ok && result.p99_ok &&
                      result.p999_ok;
    return result;
}

}  // namespace kinetic::performance
