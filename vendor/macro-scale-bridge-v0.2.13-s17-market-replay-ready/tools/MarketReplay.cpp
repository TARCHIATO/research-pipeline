#include "MarketReplay.h"

#include "FilteredMartingaleReference.h"
#include "ReferenceStatistics.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <istream>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>

namespace macro_scale_bridge::replay {
namespace {

constexpr std::string_view kExpectedHeader =
    "timestamp_ns,mid_price,rho_bid,rho_ask,tr_sigma_lob,implied_vol";
constexpr std::size_t kColumnCount = 6U;
constexpr std::size_t kTimestampRingCapacity = 1U << 17U;
constexpr std::size_t kReturnRingCapacity = 1U << 7U;
constexpr double kNanosecondsPerMillisecond = 1'000'000.0;

static_assert(is_power_of_two(kTimestampRingCapacity));
static_assert(is_power_of_two(kReturnRingCapacity));
static_assert(kTimestampRingCapacity > kMaximumHorizon);
static_assert(kReturnRingCapacity > kMicroWindow);

using TimestampRing = std::array<std::int64_t, kTimestampRingCapacity>;
using ReturnRing = std::array<double, kReturnRingCapacity>;
using ReturnWindow = std::array<double, kMicroWindow>;

[[nodiscard]] std::string_view trim(std::string_view value) noexcept {
    while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) {
        value.remove_prefix(1U);
    }
    while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) {
        value.remove_suffix(1U);
    }
    return value;
}

[[nodiscard]] std::string_view strip_carriage_return(
    std::string_view value) noexcept {
    if (!value.empty() && value.back() == '\r') {
        value.remove_suffix(1U);
    }
    return value;
}

[[nodiscard]] bool split_fields(
    const std::string_view line,
    std::array<std::string_view, kColumnCount>& fields) noexcept {
    std::size_t start{};
    for (std::size_t index = 0U; index < fields.size(); ++index) {
        const auto separator = line.find(',', start);
        if (index + 1U == fields.size()) {
            if (separator != std::string_view::npos) {
                return false;
            }
            fields[index] = trim(line.substr(start));
            return !fields[index].empty();
        }
        if (separator == std::string_view::npos) {
            return false;
        }
        fields[index] = trim(line.substr(start, separator - start));
        if (fields[index].empty()) {
            return false;
        }
        start = separator + 1U;
    }
    return false;
}

template <typename Value>
[[nodiscard]] bool parse_number(
    const std::string_view text,
    Value& value) {
    static_assert(
        std::is_same_v<Value, double> || std::is_same_v<Value, std::int64_t>);
    if constexpr (std::is_same_v<Value, double>) {
        const std::string copy{text};
        char* end{};
        value = std::strtod(copy.c_str(), &end);
        return end == copy.c_str() + copy.size();
    } else {
        const char* const first = text.data();
        const char* const last = first + text.size();
        const auto result = std::from_chars(first, last, value);
        return result.ec == std::errc{} && result.ptr == last;
    }
}

[[nodiscard]] KineticState parse_tick(
    const std::string_view line,
    const std::uint64_t line_number) {
    std::array<std::string_view, kColumnCount> fields{};
    if (!split_fields(line, fields)) {
        throw ReplayError(
            "CSV field-count error at line " + std::to_string(line_number));
    }

    KineticState tick{};
    if (!parse_number(fields[0], tick.timestamp_ns) ||
        !parse_number(fields[1], tick.mid_price) ||
        !parse_number(fields[2], tick.rho_bid) ||
        !parse_number(fields[3], tick.rho_ask) ||
        !parse_number(fields[4], tick.tr_sigma_lob) ||
        !parse_number(fields[5], tick.implied_vol)) {
        throw ReplayError(
            "CSV numeric error at line " + std::to_string(line_number));
    }
    return tick;
}

[[nodiscard]] bool nearly_equal(
    const double actual,
    const double expected) noexcept {
    constexpr double tolerance = 1.0e-9;
    if (actual == expected) {
        return true;
    }
    return std::isfinite(actual) && std::isfinite(expected) &&
           std::abs(actual - expected) <=
               tolerance + tolerance * std::abs(expected);
}

[[nodiscard]] bool equal_signal(
    const MacroSignal& actual,
    const MacroSignal& expected) noexcept {
    return actual.timestamp_ns == expected.timestamp_ns &&
           nearly_equal(actual.tau_star_ms, expected.tau_star_ms) &&
           nearly_equal(actual.mu_macro, expected.mu_macro) &&
           nearly_equal(actual.delta_sigma, expected.delta_sigma) &&
           nearly_equal(actual.discrepancy, expected.discrepancy) &&
           nearly_equal(actual.sigma_realized, expected.sigma_realized) &&
           actual.direction == expected.direction &&
           actual.volatility == expected.volatility &&
           actual.status == expected.status;
}

template <typename Value, std::size_t Capacity>
[[nodiscard]] Value& ring_at(
    std::array<Value, Capacity>& ring,
    const std::uint64_t index) noexcept {
    static_assert(is_power_of_two(Capacity));
    return ring[static_cast<std::size_t>(index) & (Capacity - 1U)];
}

template <typename Value, std::size_t Capacity>
[[nodiscard]] const Value& ring_at(
    const std::array<Value, Capacity>& ring,
    const std::uint64_t index) noexcept {
    static_assert(is_power_of_two(Capacity));
    return ring[static_cast<std::size_t>(index) & (Capacity - 1U)];
}

[[nodiscard]] std::size_t selected_horizon(
    const TimestampRing& timestamps,
    const std::uint64_t current,
    const double tau_star_ms) noexcept {
    const double target_ns = tau_star_ms * kNanosecondsPerMillisecond;
    std::size_t selected{};
    double nearest = std::numeric_limits<double>::infinity();
    for (const auto horizon : kVarianceHorizons) {
        const auto elapsed = ring_at(timestamps, current) -
                             ring_at(timestamps, current - horizon);
        const double distance =
            std::abs(static_cast<double>(elapsed) - target_ns);
        if (distance < nearest) {
            nearest = distance;
            selected = horizon;
        }
    }
    return selected;
}

void count_signal(const MacroSignal& signal, ReplayReport& report) noexcept {
    switch (signal.direction) {
    case Direction::SIGNAL_LONG:
        ++report.long_signals;
        break;
    case Direction::SIGNAL_SHORT:
        ++report.short_signals;
        break;
    case Direction::NOISE_REGIME:
        ++report.noise_signals;
        break;
    }

    switch (signal.volatility) {
    case VolatilitySignal::BUY_VOLATILITY:
        ++report.buy_volatility_signals;
        break;
    case VolatilitySignal::SELL_VOLATILITY:
        ++report.sell_volatility_signals;
        break;
    case VolatilitySignal::NEUTRAL:
        ++report.neutral_volatility_signals;
        break;
    }
}

}  // namespace

ReplayReport run_market_replay(
    std::istream& input,
    const ReplayConfig& config) {
    if (config.robust_sample_stride == 0U ||
        !std::isfinite(config.maximum_robust_relative_error) ||
        config.maximum_robust_relative_error < 0.0) {
        throw ReplayError("invalid replay configuration");
    }

    std::string line;
    if (!std::getline(input, line) || strip_carriage_return(line) != kExpectedHeader) {
        throw ReplayError("missing or invalid CSV header");
    }

    auto engine = std::make_unique<FilteredMartingaleEngine>(config.engine);
    reference::FilteredMartingaleReference oracle{config.engine};
    auto timestamps = std::make_unique<TimestampRing>();
    ReturnRing recent_returns{};
    ReplayReport report{};
    std::uint64_t session_count{};
    double previous_log_price{};
    long double robust_error_sum{};
    std::uint64_t line_number{1U};

    while (std::getline(input, line)) {
        ++line_number;
        if (line.size() > 4096U) {
            throw ReplayError(
                "CSV line exceeds 4096 bytes at line " +
                std::to_string(line_number));
        }
        const auto tick = parse_tick(strip_carriage_return(line), line_number);
        ++report.rows;
        const auto actual = engine->on_tick(tick);
        const auto expected = oracle.on_tick(tick);
        if (!equal_signal(actual, expected)) {
            ++report.parity_failures;
        }

        if (actual.status == EngineStatus::INVALID_INPUT) {
            continue;
        }
        if (actual.status == EngineStatus::RESET_AFTER_GAP) {
            ++report.gap_resets;
            session_count = 1U;
            ring_at(*timestamps, 0U) = tick.timestamp_ns;
            previous_log_price = std::log(tick.mid_price);
            continue;
        }

        const double log_price = std::log(tick.mid_price);
        if (session_count == 0U) {
            session_count = 1U;
            ring_at(*timestamps, 0U) = tick.timestamp_ns;
            previous_log_price = log_price;
        } else {
            const auto current = session_count;
            ring_at(*timestamps, current) = tick.timestamp_ns;
            ring_at(recent_returns, current) = log_price - previous_log_price;
            previous_log_price = log_price;
            ++session_count;
        }

        if (actual.status == EngineStatus::NOT_READY) {
            ++report.not_ready_ticks;
            continue;
        }

        ++report.ready_ticks;
        count_signal(actual, report);
        if ((report.ready_ticks - 1U) % config.robust_sample_stride != 0U) {
            continue;
        }

        const auto current = session_count - 1U;
        ReturnWindow window{};
        const auto first = current - kMicroWindow + 1U;
        for (std::size_t index = 0U; index < window.size(); ++index) {
            window[index] = ring_at(recent_returns, first + index);
        }
        const auto horizon = selected_horizon(
            *timestamps,
            current,
            actual.tau_star_ms);
        const double bounded =
            reference::bounded_heteroskedastic_standard_error(window, horizon);
        const double full =
            reference::full_window_heteroskedastic_standard_error(window, horizon);
        const double relative_error = full > std::numeric_limits<double>::min()
            ? std::abs(bounded - full) / full
            : (bounded <= std::numeric_limits<double>::min()
                   ? 0.0
                   : std::numeric_limits<double>::infinity());
        robust_error_sum += static_cast<long double>(relative_error);
        report.worst_robust_relative_error = std::max(
            report.worst_robust_relative_error,
            relative_error);
        ++report.robust_samples;
    }

    const auto diagnostics = engine->diagnostics();
    report.accepted_ticks = diagnostics.accepted_ticks;
    report.rejected_ticks = diagnostics.rejected_ticks;
    if (report.robust_samples > 0U) {
        report.mean_robust_relative_error = static_cast<double>(
            robust_error_sum / static_cast<long double>(report.robust_samples));
    }
    report.qualified = report.rows > 0U && report.robust_samples > 0U &&
                       report.parity_failures == 0U &&
                       report.worst_robust_relative_error <=
                           config.maximum_robust_relative_error;
    return report;
}

}  // namespace macro_scale_bridge::replay
