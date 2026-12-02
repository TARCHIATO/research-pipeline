#pragma once

#include "kinetic/ipc/ConsumerPump.h"
#include "kinetic/performance/FixedLatencyHistogram.h"
#include "kinetic/performance/LatencyGate.h"

#include <cstddef>
#include <cstdint>

namespace kinetic::performance {

struct ConsumerMetricsSnapshot final {
    std::uint64_t polls{};
    std::uint64_t idle_polls{};
    std::uint64_t control_records{};
    std::uint64_t data_records{};
    std::uint64_t applied_records{};
    std::uint64_t suppressed_records{};
    std::uint64_t rejected_records{};
    std::uint64_t latency_samples{};
    std::uint64_t latency_p50_ns{};
    std::uint64_t latency_p99_ns{};
};

// Consumer-thread-owned metrics. The caller supplies timestamps around poll()
// so the default consumer path never reads a clock or updates a histogram.
template <std::size_t BucketCount>
class ConsumerMetrics final {
public:
    explicit ConsumerMetrics(const std::uint64_t bucket_width_ns) noexcept
        : latency_(bucket_width_ns) {}

    template <typename PollResult>
    void observe(const PollResult& result,
                 const std::uint64_t latency_ns) noexcept {
        ++polls_;
        if (!result.progress) {
            ++idle_polls_;
        }
        control_records_ += result.control_records;
        data_records_ += result.data_records;
        applied_records_ += result.applied_records;
        suppressed_records_ += result.suppressed_records;
        rejected_records_ += result.rejected_records;
        latency_.record(latency_ns);
    }

    [[nodiscard]] ConsumerMetricsSnapshot snapshot() const noexcept {
        ConsumerMetricsSnapshot result{};
        result.polls = polls_;
        result.idle_polls = idle_polls_;
        result.control_records = control_records_;
        result.data_records = data_records_;
        result.applied_records = applied_records_;
        result.suppressed_records = suppressed_records_;
        result.rejected_records = rejected_records_;
        result.latency_samples = latency_.count();
        result.latency_p50_ns = latency_.percentile(0.50);
        result.latency_p99_ns = latency_.percentile(0.99);
        return result;
    }

    [[nodiscard]] LatencyGateResult latencyGate(
        const LatencyBudget& budget) const noexcept {
        return evaluateLatencyGate(latency_, budget);
    }

private:
    std::uint64_t polls_{0U};
    std::uint64_t idle_polls_{0U};
    std::uint64_t control_records_{0U};
    std::uint64_t data_records_{0U};
    std::uint64_t applied_records_{0U};
    std::uint64_t suppressed_records_{0U};
    std::uint64_t rejected_records_{0U};
    FixedLatencyHistogram<BucketCount> latency_;
};

}  // namespace kinetic::performance
