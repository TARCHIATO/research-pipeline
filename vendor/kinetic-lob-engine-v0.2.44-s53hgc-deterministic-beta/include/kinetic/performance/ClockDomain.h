#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace kinetic::performance {

enum class ClockDomainId : std::uint8_t {
    Unknown = 0,
    Monotonic = 1,
    MonotonicRaw = 2,
    Tsc = 3,
    Wall = 4,
};

struct ClockCalibrationContract final {
    ClockDomainId producer_domain{ClockDomainId::Unknown};
    ClockDomainId consumer_domain{ClockDomainId::Unknown};
    std::size_t minimum_samples{8U};
    std::uint64_t max_abs_offset_ns{10'000'000U};
    std::uint64_t max_jitter_ns{1'000U};
};

enum class ClockCalibrationStatus : std::uint8_t {
    Valid = 0,
    UnknownDomain = 1,
    InsufficientSamples = 2,
    Capacity = 3,
    OffsetOutOfRange = 4,
    JitterOutOfRange = 5,
    InvalidTimestamp = 6,
};

struct ClockCalibrationAddResult final {
    ClockCalibrationStatus status{ClockCalibrationStatus::Valid};
    std::size_t samples{};

    [[nodiscard]] bool accepted() const noexcept {
        return status == ClockCalibrationStatus::Valid;
    }
};

struct ClockCalibrationResult final {
    ClockCalibrationStatus status{ClockCalibrationStatus::InsufficientSamples};
    std::size_t samples{};
    std::int64_t offset_ns{};
    std::uint64_t jitter_ns{};

    [[nodiscard]] bool valid() const noexcept {
        return status == ClockCalibrationStatus::Valid;
    }
};

[[nodiscard]] inline bool signedTimestampDifference(
    const std::uint64_t consumer_ts_ns, const std::uint64_t producer_ts_ns,
    std::int64_t& difference_ns) noexcept {
    if (consumer_ts_ns >= producer_ts_ns) {
        const std::uint64_t difference = consumer_ts_ns - producer_ts_ns;
        if (difference >
            static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
            return false;
        }
        difference_ns = static_cast<std::int64_t>(difference);
        return true;
    }
    const std::uint64_t difference = producer_ts_ns - consumer_ts_ns;
    if (difference >
        static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) +
            1U) {
        return false;
    }
    if (difference ==
        static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) +
            1U) {
        difference_ns = std::numeric_limits<std::int64_t>::min();
        return true;
    }
    difference_ns = -static_cast<std::int64_t>(difference);
    return true;
}

[[nodiscard]] inline std::uint64_t signedMagnitude(
    const std::int64_t value) noexcept {
    if (value >= 0) {
        return static_cast<std::uint64_t>(value);
    }
    return static_cast<std::uint64_t>(-(value + 1)) + 1U;
}

[[nodiscard]] inline std::uint64_t signedDistance(
    const std::int64_t left, const std::int64_t right) noexcept {
    const bool same_sign = (left < 0) == (right < 0);
    if (same_sign) {
        const std::uint64_t left_magnitude = signedMagnitude(left);
        const std::uint64_t right_magnitude = signedMagnitude(right);
        return left_magnitude >= right_magnitude
                   ? left_magnitude - right_magnitude
                   : right_magnitude - left_magnitude;
    }
    const std::uint64_t left_magnitude = signedMagnitude(left);
    const std::uint64_t right_magnitude = signedMagnitude(right);
    if (left_magnitude > std::numeric_limits<std::uint64_t>::max() -
                             right_magnitude) {
        return std::numeric_limits<std::uint64_t>::max();
    }
    return left_magnitude + right_magnitude;
}

template <std::size_t MaxSamples>
class ClockCalibrator final {
    static_assert(MaxSamples > 0U);

public:
    [[nodiscard]] ClockCalibrationAddResult addSample(
        const std::uint64_t producer_ts_ns,
        const std::uint64_t consumer_ts_ns) noexcept {
        if (sample_count_ >= MaxSamples) {
            return {ClockCalibrationStatus::Capacity, sample_count_};
        }
        std::int64_t offset_ns = 0;
        if (!signedTimestampDifference(consumer_ts_ns, producer_ts_ns,
                                       offset_ns)) {
            return {ClockCalibrationStatus::InvalidTimestamp, sample_count_};
        }
        offsets_[sample_count_] = offset_ns;
        ++sample_count_;
        return {ClockCalibrationStatus::Valid, sample_count_};
    }

    [[nodiscard]] ClockCalibrationResult calibrate(
        const ClockCalibrationContract& contract) const noexcept {
        ClockCalibrationResult result{};
        result.samples = sample_count_;
        if (contract.producer_domain == ClockDomainId::Unknown ||
            contract.consumer_domain == ClockDomainId::Unknown) {
            result.status = ClockCalibrationStatus::UnknownDomain;
            return result;
        }
        if (sample_count_ < contract.minimum_samples) {
            result.status = ClockCalibrationStatus::InsufficientSamples;
            return result;
        }

        std::array<std::int64_t, MaxSamples> sorted = offsets_;
        for (std::size_t index = 1U; index < sample_count_; ++index) {
            const std::int64_t value = sorted[index];
            std::size_t position = index;
            while (position > 0U && sorted[position - 1U] > value) {
                sorted[position] = sorted[position - 1U];
                --position;
            }
            sorted[position] = value;
        }
        result.offset_ns = sorted[sample_count_ / 2U];
        for (std::size_t index = 0U; index < sample_count_; ++index) {
            const std::uint64_t distance =
                signedDistance(sorted[index], result.offset_ns);
            if (distance > result.jitter_ns) {
                result.jitter_ns = distance;
            }
        }
        if (signedMagnitude(result.offset_ns) > contract.max_abs_offset_ns) {
            result.status = ClockCalibrationStatus::OffsetOutOfRange;
            return result;
        }
        if (result.jitter_ns > contract.max_jitter_ns) {
            result.status = ClockCalibrationStatus::JitterOutOfRange;
            return result;
        }
        result.status = ClockCalibrationStatus::Valid;
        return result;
    }

    [[nodiscard]] std::size_t samples() const noexcept { return sample_count_; }

private:
    std::array<std::int64_t, MaxSamples> offsets_{};
    std::size_t sample_count_{0U};
};

}  // namespace kinetic::performance
