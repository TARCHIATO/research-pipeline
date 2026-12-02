#pragma once

#include "kinetic/performance/ClockCalibrationTrace.h"
#include "kinetic/performance/HostClock.h"

#include <cstddef>
#include <cstdint>
#include <utility>

namespace kinetic::performance {

enum class ClockTraceCaptureStatus : std::uint8_t {
    Accepted = 0,
    Capacity = 1,
    InvalidProducerSample = 2,
    NonMonotonicSequence = 3,
    ConsumerClockRejected = 4,
    TraceRejected = 5,
};

struct ClockTraceCaptureResult final {
    ClockTraceCaptureStatus status{ClockTraceCaptureStatus::TraceRejected};
    ClockTraceStatus trace_status{ClockTraceStatus::Valid};
    HostClockStatus clock_status{HostClockStatus::Valid};
    std::size_t samples{};
    std::uint64_t consumer_ts_ns{};

    [[nodiscard]] bool accepted() const noexcept {
        return status == ClockTraceCaptureStatus::Accepted;
    }
};

struct ClockTraceCollectorCounters final {
    std::uint64_t attempts{};
    std::uint64_t accepted{};
    std::uint64_t capacity_rejections{};
    std::uint64_t invalid_producer_samples{};
    std::uint64_t sequence_rejections{};
    std::uint64_t clock_rejections{};
    std::uint64_t trace_rejections{};
};

template <std::size_t MaxSamples, typename ClockReader = HostClockReader>
class ClockTraceCollector final {
    static_assert(MaxSamples > 0U);

public:
    explicit ClockTraceCollector(const ClockDomainId consumer_domain,
                                 ClockReader reader = ClockReader{}) noexcept
        : consumer_domain_(consumer_domain), reader_(std::move(reader)) {}

    [[nodiscard]] ClockTraceCaptureResult capture(
        const std::uint64_t sequence,
        const std::uint64_t producer_ts_ns) noexcept {
        ++counters_.attempts;
        if (trace_.size() >= MaxSamples) {
            ++counters_.capacity_rejections;
            return {ClockTraceCaptureStatus::Capacity,
                    ClockTraceStatus::Capacity, HostClockStatus::Valid,
                    trace_.size(), 0U};
        }
        if (sequence == 0U || producer_ts_ns == 0U) {
            ++counters_.invalid_producer_samples;
            return {ClockTraceCaptureStatus::InvalidProducerSample,
                    ClockTraceStatus::ZeroTimestamp, HostClockStatus::Valid,
                    trace_.size(), 0U};
        }
        const auto existing = trace_.samples();
        if (!existing.empty() && sequence <= existing.back().sequence) {
            ++counters_.sequence_rejections;
            return {ClockTraceCaptureStatus::NonMonotonicSequence,
                    ClockTraceStatus::NonMonotonicSequence,
                    HostClockStatus::Valid, trace_.size(), 0U};
        }

        const HostClockRead consumer = reader_.read(consumer_domain_);
        if (!consumer.valid()) {
            ++counters_.clock_rejections;
            return {ClockTraceCaptureStatus::ConsumerClockRejected,
                    ClockTraceStatus::Valid, consumer.status, trace_.size(),
                    0U};
        }
        const ClockTraceAddResult added = trace_.add(
            {sequence, producer_ts_ns, consumer.timestamp_ns});
        if (!added.accepted()) {
            ++counters_.trace_rejections;
            return {ClockTraceCaptureStatus::TraceRejected, added.status,
                    HostClockStatus::Valid, added.size,
                    consumer.timestamp_ns};
        }
        ++counters_.accepted;
        return {ClockTraceCaptureStatus::Accepted, ClockTraceStatus::Valid,
                HostClockStatus::Valid, added.size,
                consumer.timestamp_ns};
    }

    [[nodiscard]] const ClockCalibrationTrace<MaxSamples>& trace() const
        noexcept {
        return trace_;
    }

    [[nodiscard]] const ClockTraceCollectorCounters& counters() const
        noexcept {
        return counters_;
    }

    [[nodiscard]] ClockDomainId consumerDomain() const noexcept {
        return consumer_domain_;
    }

    [[nodiscard]] bool full() const noexcept {
        return trace_.size() == MaxSamples;
    }

    void reset() noexcept {
        trace_ = ClockCalibrationTrace<MaxSamples>{};
        counters_ = ClockTraceCollectorCounters{};
    }

private:
    ClockDomainId consumer_domain_{ClockDomainId::Unknown};
    ClockReader reader_;
    ClockCalibrationTrace<MaxSamples> trace_{};
    ClockTraceCollectorCounters counters_{};
};

}  // namespace kinetic::performance
