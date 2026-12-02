#include "ReferenceStatistics.h"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string_view>
#include <vector>

namespace {

[[nodiscard]] bool nearly_equal(
    const double actual,
    const double expected,
    const double tolerance = 1.0e-12) noexcept {
    return std::abs(actual - expected) <=
           tolerance + tolerance * std::abs(expected);
}

[[nodiscard]] bool require(
    const bool condition,
    const std::string_view message) {
    if (!condition) {
        std::cerr << "reference smoke failure: " << message << '\n';
    }
    return condition;
}

}  // namespace

int main() {
    namespace reference = macro_scale_bridge::reference;
    using macro_scale_bridge::kMaximumHorizon;
    using macro_scale_bridge::kMicroWindow;
    using macro_scale_bridge::kVarianceHorizons;

    bool valid = true;
    valid &= require(
        nearly_equal(reference::adaptive_horizon_ms(0.0), 60000.0),
        "adaptive horizon upper clamp");
    valid &= require(
        nearly_equal(reference::adaptive_horizon_ms(1000.0), 100.0),
        "adaptive horizon lower clamp");

    const std::vector<double> variance_sample{1.0, 2.0, 3.0};
    valid &= require(
        nearly_equal(reference::sample_variance(variance_sample), 1.0),
        "unbiased sample variance");

    std::vector<std::int64_t> timestamps(kMaximumHorizon + kMicroWindow);
    for (std::size_t index = 0U; index < timestamps.size(); ++index) {
        timestamps[index] = static_cast<std::int64_t>(index) * 1'000'000LL;
    }
    const auto horizon_index = reference::select_horizon_index(
        timestamps,
        timestamps.size() - 1U,
        100.0);
    valid &= require(
        kVarianceHorizons[horizon_index] == 128U,
        "nearest physical horizon selection");
    const auto tie_horizon_index = reference::select_horizon_index(
        timestamps,
        timestamps.size() - 1U,
        96.0);
    valid &= require(
        kVarianceHorizons[tie_horizon_index] == 64U,
        "horizon tie resolves to the smaller k");

    const std::vector<double> equal_returns(kMicroWindow, 0.001);
    const double robust_error =
        reference::bounded_heteroskedastic_standard_error(equal_returns, 2U);
    valid &= require(
        nearly_equal(robust_error, std::sqrt(0.0099)),
        "bounded heteroskedastic error at k=2");

    std::vector<double> log_prices(timestamps.size());
    for (std::size_t index = 1U; index < log_prices.size(); ++index) {
        const double sign = (index & 1U) == 0U ? 1.0 : -1.0;
        const double return_value = sign * (0.0001 + 0.000001 *
            static_cast<double>(index % 17U));
        log_prices[index] = log_prices[index - 1U] + return_value;
    }

    const auto ratio = reference::variance_ratio(
        log_prices,
        log_prices.size() - 1U,
        kMaximumHorizon);
    valid &= require(
        std::isfinite(ratio.variance_ratio) && ratio.variance_ratio >= 0.0,
        "finite non-negative variance ratio");
    valid &= require(
        std::isfinite(ratio.standard_error) && ratio.standard_error > 0.0,
        "finite positive robust standard error");
    valid &= require(std::isfinite(ratio.z_star), "finite robust statistic");

    constexpr std::size_t realized_horizon = 4U;
    const std::vector<double> linear_log_prices{0.0, 0.001, 0.002, 0.003, 0.004};
    const std::vector<std::int64_t> second_timestamps{
        0LL,
        1'000'000'000LL,
        2'000'000'000LL,
        3'000'000'000LL,
        4'000'000'000LL,
    };
    const double realized = reference::realized_volatility(
        linear_log_prices,
        second_timestamps,
        realized_horizon,
        realized_horizon);
    valid &= require(
        nearly_equal(realized, std::sqrt(5896800.0e-6)),
        "annualized realized volatility");

    if (!valid) {
        return EXIT_FAILURE;
    }
    std::cout << "FMD Phase 2 reference statistics smoke test: OK\n";
    return EXIT_SUCCESS;
}
