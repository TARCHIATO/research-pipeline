#pragma once

#include "kinetic/performance/ClockCalibrationDeployment.h"
#include "kinetic/performance/ClockCalibrationTraceCodec.h"

#include <cstddef>
#include <cstdint>
#include <span>

namespace kinetic::performance {

enum class ClockWireReplayStatus : std::uint8_t {
    Valid = 0,
    DecodeRejected = 1,
    QualityRejected = 2,
    ProfileRejected = 3,
};

struct ClockWireReplayResult final {
    ClockWireReplayStatus status{ClockWireReplayStatus::DecodeRejected};
    ClockTraceCodecResult codec{};
    ClockDeploymentCalibration deployment{};

    [[nodiscard]] bool valid() const noexcept {
        return status == ClockWireReplayStatus::Valid;
    }
};

template <std::size_t MaxSamples>
[[nodiscard]] ClockWireReplayResult replayClockCalibrationWire(
    const std::span<const std::byte> wire,
    const ClockCalibrationContract& contract,
    const std::uint64_t calibrated_at_ns,
    const std::uint64_t expires_at_ns,
    const bool require_contiguous_sequences = true,
    const bool require_monotonic_timestamps = true) noexcept {
    ClockWireReplayResult result{};
    ClockCalibrationTrace<MaxSamples> trace;
    result.codec = decodeClockCalibrationTrace(wire, trace);
    if (!result.codec.valid()) {
        return result;
    }
    result.deployment = buildDeploymentCalibration(
        trace, contract, calibrated_at_ns, expires_at_ns,
        require_contiguous_sequences, require_monotonic_timestamps);
    if (result.deployment.status == ClockDeploymentStatus::Valid) {
        result.status = ClockWireReplayStatus::Valid;
    } else if (result.deployment.status ==
               ClockDeploymentStatus::TraceQualityRejected) {
        result.status = ClockWireReplayStatus::QualityRejected;
    } else {
        result.status = ClockWireReplayStatus::ProfileRejected;
    }
    return result;
}

}  // namespace kinetic::performance
