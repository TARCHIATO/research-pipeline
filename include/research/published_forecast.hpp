#pragma once
#include "research/contracts.hpp"
#include <array>
namespace research {
using ModelDigest = std::array<std::uint8_t, 32>;
enum class ForecastOrigin : std::uint8_t { absent, learned, zero_reference };
// Values are currency/asset (mean/quantiles) and currency^2/asset^2
// (residual second moment). Label is mid change after declared action latency.
// No estimate of parameter uncertainty is claimed by this schema.
struct PublishedForecastConfig final {
    bool enabled{}, allow_zero_reference{};
    std::uint64_t source{}, model_version{}, minimum_support{128};
    ModelDigest model_sha256{};
    Time model_available{};
    Duration latency{};
    Price tick{};
    bool native_enabled{}; // Explicit source-owned native publication mode.
};
struct PublishedForecast final {
    std::uint64_t source{}, based_on_event{}, model_version{}, support{};
    ModelDigest model_sha256{};
    Stamp basis{};
    Time available{}, valid_until{};
    Duration latency{}, horizon{};
    double mean{}, residual_second_moment{}, q10{}, q50{}, q90{};
    ForecastOrigin origin{ForecastOrigin::absent};
    Status reason{Status::unavailable};
    bool pooled{};
    constexpr bool operator==(const PublishedForecast&) const noexcept = default;
};
} // namespace research
