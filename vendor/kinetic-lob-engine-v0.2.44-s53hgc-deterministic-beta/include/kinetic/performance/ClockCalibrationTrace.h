#pragma once

#include "kinetic/performance/ClockDomain.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace kinetic::performance {

struct ClockCalibrationSample final {
    std::uint64_t sequence{};
    std::uint64_t producer_ts_ns{};
    std::uint64_t consumer_ts_ns{};
};

enum class ClockTraceStatus : std::uint8_t {
    Valid = 0,
    Capacity = 1,
    ZeroTimestamp = 2,
    NonMonotonicSequence = 3,
};

struct ClockTraceAddResult final {
    ClockTraceStatus status{ClockTraceStatus::Valid};
    std::size_t size{};

    [[nodiscard]] bool accepted() const noexcept {
        return status == ClockTraceStatus::Valid;
    }
};

template <std::size_t MaxSamples>
class ClockCalibrationTrace final {
    static_assert(MaxSamples > 0U);

public:
    [[nodiscard]] ClockTraceAddResult add(
        const ClockCalibrationSample sample) noexcept {
        if (size_ >= MaxSamples) {
            return {ClockTraceStatus::Capacity, size_};
        }
        if (sample.sequence == 0U || sample.producer_ts_ns == 0U ||
            sample.consumer_ts_ns == 0U) {
            return {ClockTraceStatus::ZeroTimestamp, size_};
        }
        if (size_ != 0U && sample.sequence <= samples_[size_ - 1U].sequence) {
            return {ClockTraceStatus::NonMonotonicSequence, size_};
        }
        samples_[size_] = sample;
        ++size_;
        return {ClockTraceStatus::Valid, size_};
    }

    [[nodiscard]] ClockCalibrationResult calibrate(
        const ClockCalibrationContract& contract) const noexcept {
        ClockCalibrator<MaxSamples> calibrator;
        for (std::size_t index = 0U; index < size_; ++index) {
            const ClockCalibrationAddResult added = calibrator.addSample(
                samples_[index].producer_ts_ns, samples_[index].consumer_ts_ns);
            if (!added.accepted()) {
                ClockCalibrationResult result{};
                result.status = added.status == ClockCalibrationStatus::Capacity
                                    ? ClockCalibrationStatus::Capacity
                                    : ClockCalibrationStatus::InvalidTimestamp;
                result.samples = added.samples;
                return result;
            }
        }
        return calibrator.calibrate(contract);
    }

    [[nodiscard]] std::size_t size() const noexcept { return size_; }

    [[nodiscard]] std::span<const ClockCalibrationSample> samples() const
        noexcept {
        return std::span<const ClockCalibrationSample>(samples_.data(), size_);
    }

    [[nodiscard]] std::uint32_t checksum() const noexcept {
        std::uint32_t hash = 2166136261U;
        for (const std::byte byte : std::as_bytes(samples())) {
            hash ^= std::to_integer<std::uint8_t>(byte);
            hash *= 16777619U;
        }
        return hash;
    }

private:
    std::array<ClockCalibrationSample, MaxSamples> samples_{};
    std::size_t size_{0U};
};

}  // namespace kinetic::performance
