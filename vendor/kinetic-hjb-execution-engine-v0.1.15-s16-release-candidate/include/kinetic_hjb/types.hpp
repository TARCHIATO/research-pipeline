#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <type_traits>

namespace kinetic_hjb {

inline constexpr std::size_t cache_line_size = 64;

namespace detail {

[[nodiscard]] inline std::uint64_t floating_bits(double value) noexcept {
    std::uint64_t bits = std::bit_cast<std::uint64_t>(value);
#if defined(__clang__) || defined(__GNUC__)
    // Fast-math lets the optimizer assume floating-point inputs are finite.
    // Passing the integer representation through an empty asm output keeps
    // validation effective without emitting an instruction on GCC/Clang.
    __asm__ __volatile__("" : "+r"(bits));
#endif
    return bits;
}

[[nodiscard]] inline bool is_finite(double value) noexcept {
    constexpr std::uint64_t exponent_mask = UINT64_C(0x7ff0000000000000);
    return (floating_bits(value) & exponent_mask) != exponent_mask;
}

[[nodiscard]] inline bool is_finite_non_negative(double value) noexcept {
    constexpr std::uint64_t exponent_mask = UINT64_C(0x7ff0000000000000);
    constexpr std::uint64_t sign_mask = UINT64_C(0x8000000000000000);
    const std::uint64_t bits = floating_bits(value);
    const std::uint64_t magnitude = bits & ~sign_mask;
    return (bits & exponent_mask) != exponent_mask &&
           ((bits & sign_mask) == 0U || magnitude == 0U);
}

[[nodiscard]] inline bool is_finite_positive(double value) noexcept {
    constexpr std::uint64_t exponent_mask = UINT64_C(0x7ff0000000000000);
    constexpr std::uint64_t sign_mask = UINT64_C(0x8000000000000000);
    const std::uint64_t bits = floating_bits(value);
    return (bits & exponent_mask) != exponent_mask && (bits & sign_mask) == 0U &&
           (bits & ~sign_mask) != 0U;
}

inline void require(bool condition, std::string_view message) {
    if (!condition) {
        throw std::invalid_argument(message.data());
    }
}

} // namespace detail

struct alignas(cache_line_size) KineticState final {
    double rho_lob{};
    double trace_sigma_lob{};
    double macro_volatility{};
    std::uint64_t timestamp_ns{};
    std::array<std::byte, 32> reserved{};
};

static_assert(alignof(KineticState) == cache_line_size);
static_assert(sizeof(KineticState) == cache_line_size);
static_assert(std::is_standard_layout_v<KineticState>);
static_assert(std::is_trivially_copyable_v<KineticState>);

enum class TimestampPolicy : std::uint8_t {
    strictly_increasing,
    non_decreasing,
};

struct EngineConfig final {
    double eta_0{};
    double alpha{};
    double risk_aversion{};
    double time_horizon_seconds{};
    double terminal_penalty{};
    double rho_min{};
    double eta_min{};
    double eta_max{};
    std::uint64_t max_state_age_ns{};
    TimestampPolicy timestamp_policy{TimestampPolicy::strictly_increasing};

    void validate() const {
        detail::require(detail::is_finite_positive(eta_0), "eta_0 must be finite and positive");
        detail::require(detail::is_finite_non_negative(alpha),
                        "alpha must be finite and non-negative");
        detail::require(detail::is_finite_non_negative(risk_aversion),
                        "risk_aversion must be finite and non-negative");
        detail::require(detail::is_finite_positive(time_horizon_seconds),
                        "time_horizon_seconds must be finite and positive");
        detail::require(detail::is_finite_positive(terminal_penalty),
                        "terminal_penalty must be finite and positive");
        detail::require(detail::is_finite_positive(rho_min),
                        "rho_min must be finite and positive");
        detail::require(detail::is_finite_positive(eta_min),
                        "eta_min must be finite and positive");
        detail::require(detail::is_finite_positive(eta_max),
                        "eta_max must be finite and positive");
        detail::require(eta_min <= eta_max, "eta_min must not exceed eta_max");
        detail::require(timestamp_policy == TimestampPolicy::strictly_increasing ||
                            timestamp_policy == TimestampPolicy::non_decreasing,
                        "timestamp_policy is invalid");
    }
};

static_assert(std::is_standard_layout_v<EngineConfig>);
static_assert(std::is_trivially_copyable_v<EngineConfig>);

enum class UpdateResult : std::uint8_t {
    published,
    invalid_state,
    stale_timestamp,
    clock_required,
    future_timestamp,
    expired_state,
    unstable_integration,
};

[[nodiscard]] constexpr std::string_view to_string(UpdateResult result) noexcept {
    switch (result) {
    case UpdateResult::published:
        return "published";
    case UpdateResult::invalid_state:
        return "invalid_state";
    case UpdateResult::stale_timestamp:
        return "stale_timestamp";
    case UpdateResult::clock_required:
        return "clock_required";
    case UpdateResult::future_timestamp:
        return "future_timestamp";
    case UpdateResult::expired_state:
        return "expired_state";
    case UpdateResult::unstable_integration:
        return "unstable_integration";
    }
    return "unknown";
}

enum class SolverMethod : std::uint8_t {
    rk4,
    exact_frozen_coefficients,
};

struct SnapshotMetadata final {
    double eta_kin{};
    double macro_volatility{};
    std::uint64_t timestamp_ns{};
    std::uint64_t generation{};
};

enum class RateEvaluationStatus : std::uint8_t {
    valid,
    invalid_query,
    non_finite_rate,
};

[[nodiscard]] constexpr std::string_view to_string(RateEvaluationStatus status) noexcept {
    switch (status) {
    case RateEvaluationStatus::valid:
        return "valid";
    case RateEvaluationStatus::invalid_query:
        return "invalid_query";
    case RateEvaluationStatus::non_finite_rate:
        return "non_finite_rate";
    }
    return "unknown";
}

struct RateEvaluation final {
    double optimal_rate{};
    double riccati_coefficient{};
    SnapshotMetadata metadata{};
    RateEvaluationStatus status{RateEvaluationStatus::invalid_query};
};

static_assert(std::is_standard_layout_v<RateEvaluation>);
static_assert(std::is_trivially_copyable_v<RateEvaluation>);

} // namespace kinetic_hjb
