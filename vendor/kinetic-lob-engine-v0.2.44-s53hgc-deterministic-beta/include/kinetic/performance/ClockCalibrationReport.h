#pragma once

#include "kinetic/performance/ClockCalibrationTrace.h"

#include <cstddef>
#include <cstdint>

namespace kinetic::performance {

struct ClockCalibrationReport final {
    bool accepted{false};
    std::size_t samples{};
    std::uint64_t sequence_gaps{};
    std::uint64_t producer_regressions{};
    std::uint64_t consumer_regressions{};
    std::uint32_t trace_checksum{};
    ClockCalibrationResult calibration{};
};

template <std::size_t MaxSamples>
[[nodiscard]] ClockCalibrationReport makeClockCalibrationReport(
    const ClockCalibrationTrace<MaxSamples>& trace,
    const ClockCalibrationContract& contract,
    const bool require_contiguous_sequences = true,
    const bool require_monotonic_timestamps = true) noexcept {
    ClockCalibrationReport report{};
    report.samples = trace.size();
    report.trace_checksum = trace.checksum();
    const auto samples = trace.samples();
    for (std::size_t index = 1U; index < samples.size(); ++index) {
        const ClockCalibrationSample& previous = samples[index - 1U];
        const ClockCalibrationSample& current = samples[index];
        if (current.sequence != previous.sequence + 1U) {
            ++report.sequence_gaps;
        }
        if (current.producer_ts_ns < previous.producer_ts_ns) {
            ++report.producer_regressions;
        }
        if (current.consumer_ts_ns < previous.consumer_ts_ns) {
            ++report.consumer_regressions;
        }
    }
    report.calibration = trace.calibrate(contract);
    const bool sequence_ok =
        !require_contiguous_sequences || report.sequence_gaps == 0U;
    const bool timestamps_ok =
        !require_monotonic_timestamps ||
        (report.producer_regressions == 0U &&
         report.consumer_regressions == 0U);
    report.accepted = sequence_ok && timestamps_ok &&
                      report.calibration.valid();
    return report;
}

}  // namespace kinetic::performance
