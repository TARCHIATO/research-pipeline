#pragma once

#include "kinetic/contract/CanonicalRecord.h"
#include "kinetic/performance/ClockDomain.h"
#include "kinetic/performance/LatencyCampaign.h"

#include <cstdint>
#include <limits>

namespace kinetic::performance {

struct EndToEndTimestampObservation final {
    bool valid{false};
    bool clock_regression{false};
    std::uint64_t latency_ns{};
};

[[nodiscard]] inline bool applyClockOffset(
    const std::uint64_t producer_ts_ns, const std::int64_t offset_ns,
    std::uint64_t& adjusted_producer_ts_ns) noexcept {
    if (offset_ns >= 0) {
        const auto magnitude = static_cast<std::uint64_t>(offset_ns);
        if (producer_ts_ns >
            std::numeric_limits<std::uint64_t>::max() - magnitude) {
            return false;
        }
        adjusted_producer_ts_ns = producer_ts_ns + magnitude;
        return true;
    }
    const std::uint64_t magnitude = signedMagnitude(offset_ns);
    if (producer_ts_ns < magnitude) {
        return false;
    }
    adjusted_producer_ts_ns = producer_ts_ns - magnitude;
    return true;
}

[[nodiscard]] inline EndToEndTimestampObservation observeTimestamp(
    const contract::CanonicalRecord& record,
    const std::uint64_t consumer_ts_ns,
    const std::int64_t producer_to_consumer_offset_ns) noexcept {
    std::uint64_t adjusted_producer_ts_ns = 0U;
    if (record.engine_pub_ts_ns == 0U ||
        !applyClockOffset(record.engine_pub_ts_ns,
                          producer_to_consumer_offset_ns,
                          adjusted_producer_ts_ns)) {
        return {false, false, 0U};
    }
    if (consumer_ts_ns < adjusted_producer_ts_ns) {
        return {false, true, 0U};
    }
    return {true, false, consumer_ts_ns - adjusted_producer_ts_ns};
}

[[nodiscard]] inline EndToEndTimestampObservation observeTimestamp(
    const contract::CanonicalRecord& record,
    const std::uint64_t consumer_ts_ns) noexcept {
    return observeTimestamp(record, consumer_ts_ns, 0);
}

struct EndToEndLatencyResult final {
    bool accepted{false};
    std::uint64_t invalid_timestamps{};
    std::uint64_t clock_regressions{};
    LatencyCampaignResult campaign{};
};

// Timestamp-aware wrapper around the bounded campaign. It owns no clock and
// accepts timestamps supplied by the harness, so the production consumer can
// keep timestamp acquisition and accounting outside its critical path.
template <std::size_t BucketCount>
class EndToEndLatencyCampaign final {
public:
    EndToEndLatencyCampaign(const std::uint64_t bucket_width_ns,
                            const LatencyCampaignConfig config) noexcept
        : campaign_(bucket_width_ns, config) {}

    void observe(const contract::CanonicalRecord& record,
                 const std::uint64_t consumer_ts_ns) noexcept {
        const EndToEndTimestampObservation observation =
            observeTimestamp(record, consumer_ts_ns);
        observeObservation(observation);
    }

    void observe(const contract::CanonicalRecord& record,
                 const std::uint64_t consumer_ts_ns,
                 const std::int64_t producer_to_consumer_offset_ns) noexcept {
        const EndToEndTimestampObservation observation = observeTimestamp(
            record, consumer_ts_ns, producer_to_consumer_offset_ns);
        observeObservation(observation);
    }

    [[nodiscard]] std::uint64_t invalidTimestamps() const noexcept {
        return invalid_timestamps_;
    }

private:
    void observeObservation(
        const EndToEndTimestampObservation observation) noexcept {
        if (!observation.valid) {
            ++invalid_timestamps_;
            if (observation.clock_regression) {
                ++clock_regressions_;
            }
            return;
        }
        campaign_.observe(observation.latency_ns);
    }

public:
    [[nodiscard]] EndToEndLatencyResult result() const noexcept {
        EndToEndLatencyResult result{};
        result.invalid_timestamps = invalid_timestamps_;
        result.clock_regressions = clock_regressions_;
        result.campaign = campaign_.result();
        result.accepted = result.campaign.accepted &&
                          result.invalid_timestamps == 0U &&
                          result.clock_regressions == 0U;
        return result;
    }

private:
    LatencyCampaign<BucketCount> campaign_;
    std::uint64_t invalid_timestamps_{0U};
    std::uint64_t clock_regressions_{0U};
};

}  // namespace kinetic::performance
