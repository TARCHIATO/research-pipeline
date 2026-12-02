#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace kinetic::performance {

template <std::size_t BucketCount>
class FixedLatencyHistogram final {
public:
    explicit FixedLatencyHistogram(std::uint64_t bucket_width_ns) noexcept
        : bucket_width_ns_(bucket_width_ns) {}

    void record(const std::uint64_t latency_ns) noexcept {
        const std::uint64_t index =
            bucket_width_ns_ == 0U ? 0U : latency_ns / bucket_width_ns_;
        const std::size_t bucket = index >= BucketCount
                                       ? BucketCount - 1U
                                       : static_cast<std::size_t>(index);
        ++buckets_[bucket];
        ++count_;
    }

    [[nodiscard]] std::uint64_t count() const noexcept { return count_; }

    [[nodiscard]] std::uint64_t percentile(double fraction) const noexcept {
        if (count_ == 0U) {
            return 0U;
        }
        if (fraction < 0.0) {
            fraction = 0.0;
        } else if (fraction > 1.0) {
            fraction = 1.0;
        }
        const std::uint64_t rank = static_cast<std::uint64_t>(
            fraction * static_cast<double>(count_ - 1U));
        std::uint64_t cumulative = 0U;
        for (std::size_t index = 0U; index < BucketCount; ++index) {
            cumulative += buckets_[index];
            if (cumulative > rank) {
                return static_cast<std::uint64_t>(index) * bucket_width_ns_;
            }
        }
        return static_cast<std::uint64_t>(BucketCount - 1U) * bucket_width_ns_;
    }

private:
    std::array<std::uint64_t, BucketCount> buckets_{};
    std::uint64_t bucket_width_ns_{1U};
    std::uint64_t count_{0U};
};

}  // namespace kinetic::performance
