#pragma once

#include "kinetic/performance/LatencyCampaign.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace kinetic::performance {

struct LatencyMultiRunResult final {
    bool accepted{false};
    bool truncated{false};
    std::size_t requested_runs{};
    std::size_t executed_runs{};
    std::size_t accepted_runs{};
    std::uint64_t dropped_samples{};
    std::uint64_t worst_p50_ns{};
    std::uint64_t worst_p99_ns{};
    std::uint64_t worst_p999_ns{};
};

template <std::size_t MaxRuns, std::size_t BucketCount>
class LatencyCampaignRunner final {
public:
    explicit LatencyCampaignRunner(const std::uint64_t bucket_width_ns,
                                   const LatencyCampaignConfig config) noexcept
        : bucket_width_ns_(bucket_width_ns), config_(config) {}

    // SampleSource is called once per warm-up or measured sample as
    // source(run_index, sample_index) and must return an externally measured
    // latency in nanoseconds. No allocation or clock access occurs here.
    template <typename SampleSource>
    [[nodiscard]] LatencyMultiRunResult run(const std::size_t requested_runs,
                                            SampleSource&& source) noexcept {
        LatencyMultiRunResult result{};
        result.requested_runs = requested_runs;
        result.truncated = requested_runs > MaxRuns;
        const std::size_t run_count = requested_runs < MaxRuns
                                          ? requested_runs
                                          : MaxRuns;
        result.executed_runs = run_count;

        for (std::size_t run = 0U; run < run_count; ++run) {
            LatencyCampaign<BucketCount> campaign(bucket_width_ns_, config_);
            const std::uint64_t total_samples =
                config_.warmup_samples + config_.sample_capacity;
            for (std::uint64_t sample = 0U; sample < total_samples; ++sample) {
                campaign.observe(source(run, sample));
            }
            const LatencyCampaignResult campaign_result = campaign.result();
            result.dropped_samples += campaign_result.dropped_samples;
            if (campaign_result.accepted) {
                ++result.accepted_runs;
            }
            if (campaign_result.gate.p50_ns > result.worst_p50_ns) {
                result.worst_p50_ns = campaign_result.gate.p50_ns;
            }
            if (campaign_result.gate.p99_ns > result.worst_p99_ns) {
                result.worst_p99_ns = campaign_result.gate.p99_ns;
            }
            if (campaign_result.gate.p999_ns > result.worst_p999_ns) {
                result.worst_p999_ns = campaign_result.gate.p999_ns;
            }
        }
        result.accepted = requested_runs > 0U && !result.truncated &&
                          result.executed_runs == result.accepted_runs &&
                          result.dropped_samples == 0U;
        return result;
    }

private:
    std::uint64_t bucket_width_ns_{};
    LatencyCampaignConfig config_{};
};

}  // namespace kinetic::performance
