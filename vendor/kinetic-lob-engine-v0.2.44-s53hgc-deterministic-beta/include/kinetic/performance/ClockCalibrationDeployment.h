#pragma once

#include "kinetic/performance/ClockCalibrationProfile.h"
#include "kinetic/performance/ClockCalibrationReport.h"

#include <cstddef>
#include <cstdint>

namespace kinetic::performance {

enum class ClockDeploymentStatus : std::uint8_t {
    Valid = 0,
    TraceQualityRejected = 1,
    ProfileRejected = 2,
};

struct ClockDeploymentCalibration final {
    ClockDeploymentStatus status{ClockDeploymentStatus::TraceQualityRejected};
    ClockCalibrationReport report{};
    ClockCalibrationProfile profile{};

    [[nodiscard]] bool valid() const noexcept {
        return status == ClockDeploymentStatus::Valid;
    }
};

template <std::size_t MaxSamples>
[[nodiscard]] ClockDeploymentCalibration buildDeploymentCalibration(
    const ClockCalibrationTrace<MaxSamples>& trace,
    const ClockCalibrationContract& contract,
    const std::uint64_t calibrated_at_ns,
    const std::uint64_t expires_at_ns,
    const bool require_contiguous_sequences = true,
    const bool require_monotonic_timestamps = true) noexcept {
    ClockDeploymentCalibration result{};
    result.report = makeClockCalibrationReport(
        trace, contract, require_contiguous_sequences,
        require_monotonic_timestamps);
    if (!result.report.accepted) {
        return result;
    }
    const ClockProfileBuildResult profile = makeClockCalibrationProfile(
        contract, result.report.calibration, calibrated_at_ns, expires_at_ns);
    if (!profile.valid()) {
        result.status = ClockDeploymentStatus::ProfileRejected;
        return result;
    }
    result.profile = profile.profile;
    result.status = ClockDeploymentStatus::Valid;
    return result;
}

}  // namespace kinetic::performance
