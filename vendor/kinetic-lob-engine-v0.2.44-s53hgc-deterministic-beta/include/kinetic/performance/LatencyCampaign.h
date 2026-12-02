#pragma once

#include "kinetic/performance/LatencyGate.h"

#include <cstddef>
#include <cstdint>

namespace kinetic::performance {

struct LatencyCampaignConfig final {
    std::uint64_t warmup_samples{1000U};
    std::uint64_t sample_capacity{1'000'000U};
    LatencyBudget budget{};
};

struct LatencyCampaignResult final {
    bool accepted{false};
    bool complete{false};
    std::uint64_t warmup_samples{};
    std::uint64_t measured_samples{};
    std::uint64_t dropped_samples{};
    LatencyGateResult gate{};
};

// Single-thread-owned, bounded campaign collector. Timestamp acquisition is
// intentionally external: the hot consumer path can use a caller-provided
// timestamp source, while this object only performs integer accounting and a
// fixed histogram update.
template <std::size_t BucketCount>
class LatencyCampaign final {
public:
    LatencyCampaign(const std::uint64_t bucket_width_ns,
                    const LatencyCampaignConfig config) noexcept
        : histogram_(bucket_width_ns), config_(config) {}

    void observe(const std::uint64_t latency_ns) noexcept {
        if (warmup_seen_ < config_.warmup_samples) {
            ++warmup_seen_;
            return;
        }
        if (measured_seen_ >= config_.sample_capacity) {
            ++dropped_samples_;
            return;
        }
        histogram_.record(latency_ns);
        ++measured_seen_;
    }

    [[nodiscard]] bool complete() const noexcept {
        return measured_seen_ >= config_.sample_capacity;
    }

    [[nodiscard]] LatencyCampaignResult result() const noexcept {
        LatencyCampaignResult result{};
        result.complete = complete();
        result.warmup_samples = warmup_seen_;
        result.measured_samples = measured_seen_;
        result.dropped_samples = dropped_samples_;
        result.gate = evaluateLatencyGate(histogram_, config_.budget);
        result.accepted = result.complete && result.dropped_samples == 0U &&
                          result.gate.accepted;
        return result;
    }

    [[nodiscard]] const FixedLatencyHistogram<BucketCount>& histogram() const
        noexcept {
        return histogram_;
    }

private:
    FixedLatencyHistogram<BucketCount> histogram_;
    LatencyCampaignConfig config_{};
    std::uint64_t warmup_seen_{0U};
    std::uint64_t measured_seen_{0U};
    std::uint64_t dropped_samples_{0U};
};

}  // namespace kinetic::performance
