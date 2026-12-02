#pragma once

#include "kinetic/performance/ClockCalibrationDeployment.h"
#include "kinetic/performance/ClockCalibrationTraceCodec.h"
#include "kinetic/performance/ClockTraceCollector.h"

#include <cstddef>
#include <cstdint>
#include <utility>

namespace kinetic::performance {

enum class ClockSessionCaptureStatus : std::uint8_t {
    Accepted = 0,
    CollectorRejected = 1,
    AlreadyFinalized = 2,
};

struct ClockSessionCaptureResult final {
    ClockSessionCaptureStatus status{ClockSessionCaptureStatus::CollectorRejected};
    ClockTraceCaptureResult capture{};

    [[nodiscard]] bool accepted() const noexcept {
        return status == ClockSessionCaptureStatus::Accepted;
    }
};

enum class ClockSessionFinalizeStatus : std::uint8_t {
    Valid = 0,
    AlreadyFinalized = 1,
    InvalidLifetime = 2,
    TraceQualityRejected = 3,
    ProfileRejected = 4,
    EncodeRejected = 5,
};

struct ClockSessionFinalizeResult final {
    ClockSessionFinalizeStatus status{
        ClockSessionFinalizeStatus::TraceQualityRejected};
    ClockDeploymentCalibration deployment{};
    ClockTraceCodecResult codec{};

    [[nodiscard]] bool valid() const noexcept {
        return status == ClockSessionFinalizeStatus::Valid;
    }
};

template <std::size_t MaxSamples, typename ClockReader = HostClockReader>
class ClockCalibrationSession final {
public:
    explicit ClockCalibrationSession(
        const ClockCalibrationContract& contract,
        ClockReader reader = ClockReader{}) noexcept
        : contract_(contract),
          collector_(contract.consumer_domain, std::move(reader)) {}

    [[nodiscard]] ClockSessionCaptureResult capture(
        const std::uint64_t sequence,
        const std::uint64_t producer_ts_ns) noexcept {
        if (finalized_) {
            return {ClockSessionCaptureStatus::AlreadyFinalized, {}};
        }
        const ClockTraceCaptureResult captured =
            collector_.capture(sequence, producer_ts_ns);
        return {captured.accepted() ? ClockSessionCaptureStatus::Accepted
                                    : ClockSessionCaptureStatus::CollectorRejected,
                captured};
    }

    [[nodiscard]] ClockSessionFinalizeResult finalize(
        const std::uint64_t calibrated_at_ns,
        const std::uint64_t expires_at_ns,
        ClockTraceWireBuffer<MaxSamples>& wire_output,
        ClockCalibrationProfile& profile_output) noexcept {
        ClockSessionFinalizeResult result{};
        if (finalized_) {
            result.status = ClockSessionFinalizeStatus::AlreadyFinalized;
            return result;
        }
        if (calibrated_at_ns == 0U ||
            (expires_at_ns != 0U && expires_at_ns <= calibrated_at_ns)) {
            result.status = ClockSessionFinalizeStatus::InvalidLifetime;
            return result;
        }

        result.deployment = buildDeploymentCalibration(
            collector_.trace(), contract_, calibrated_at_ns, expires_at_ns);
        if (result.deployment.status ==
            ClockDeploymentStatus::TraceQualityRejected) {
            result.status = ClockSessionFinalizeStatus::TraceQualityRejected;
            return result;
        }
        if (result.deployment.status == ClockDeploymentStatus::ProfileRejected) {
            result.status = ClockSessionFinalizeStatus::ProfileRejected;
            return result;
        }

        ClockTraceWireBuffer<MaxSamples> staged_wire{};
        result.codec =
            encodeClockCalibrationTrace(collector_.trace(), staged_wire);
        if (!result.codec.valid()) {
            result.status = ClockSessionFinalizeStatus::EncodeRejected;
            return result;
        }
        wire_output = staged_wire;
        profile_output = result.deployment.profile;
        finalized_ = true;
        result.status = ClockSessionFinalizeStatus::Valid;
        return result;
    }

    [[nodiscard]] const ClockTraceCollector<MaxSamples, ClockReader>& collector()
        const noexcept {
        return collector_;
    }

    [[nodiscard]] bool finalized() const noexcept { return finalized_; }

private:
    ClockCalibrationContract contract_{};
    ClockTraceCollector<MaxSamples, ClockReader> collector_;
    bool finalized_{false};
};

}  // namespace kinetic::performance
