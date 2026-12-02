#pragma once

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace klsv::utils {

/** Analytic call value and spot Greeks. */
struct BlackScholesCall {
    double price{}; ///< No-dividend call value.
    double delta{}; ///< First spot derivative.
    double gamma{}; ///< Second spot derivative.
};

namespace detail {

[[nodiscard]] inline double digital_limit(const double value) noexcept {
    if (value > 0.0) {
        return 1.0;
    }
    if (value < 0.0) {
        return 0.0;
    }
    return 0.5;
}

} // namespace detail

/** Analytic no-dividend Black-Scholes call used as a validation oracle. */
[[nodiscard]] inline BlackScholesCall black_scholes_call(const double spot, const double strike,
                                                         const double maturity, const double rate,
                                                         const double volatility) noexcept {
    if (!std::isfinite(spot) || !std::isfinite(strike) || !std::isfinite(maturity) ||
        !std::isfinite(rate) || !std::isfinite(volatility) || spot <= 0.0 || strike <= 0.0 ||
        maturity < 0.0 || volatility < 0.0) {
        const double invalid = std::numeric_limits<double>::quiet_NaN();
        return {invalid, invalid, invalid};
    }
    if (maturity == 0.0) {
        const double moneyness = spot - strike;
        return {std::max(moneyness, 0.0), detail::digital_limit(moneyness), 0.0};
    }
    const double discounted_strike = strike * std::exp(-rate * maturity);
    if (volatility == 0.0) {
        const double discounted_moneyness = spot - discounted_strike;
        return {std::max(discounted_moneyness, 0.0), detail::digital_limit(discounted_moneyness),
                0.0};
    }
    const double root_time = std::sqrt(maturity);
    const double d1 =
        (std::log(spot / strike) + (rate + 0.5 * volatility * volatility) * maturity) /
        (volatility * root_time);
    const double d2 = d1 - volatility * root_time;
    const auto normal_cdf = [](const double value) {
        return 0.5 * std::erfc(-value / std::numbers::sqrt2);
    };
    const double normal_density = std::exp(-0.5 * d1 * d1) / std::sqrt(2.0 * std::numbers::pi);
    return {spot * normal_cdf(d1) - strike * std::exp(-rate * maturity) * normal_cdf(d2),
            normal_cdf(d1), normal_density / (spot * volatility * root_time)};
}

/** Implied volatility obtained by monotone bisection of the call formula. */
[[nodiscard]] inline double implied_volatility_call(const double market_price, const double spot,
                                                    const double strike, const double maturity,
                                                    const double rate) noexcept {
    if (!std::isfinite(market_price) || !std::isfinite(spot) || !std::isfinite(strike) ||
        !std::isfinite(maturity) || !std::isfinite(rate) || spot <= 0.0 || strike <= 0.0 ||
        maturity <= 0.0) {
        return std::numeric_limits<double>::quiet_NaN();
    }
    const double intrinsic = std::max(0.0, spot - strike * std::exp(-rate * maturity));
    if (market_price < intrinsic || market_price >= spot) {
        return std::numeric_limits<double>::quiet_NaN();
    }
    if (market_price == intrinsic) {
        return 0.0;
    }
    double lower = 0.0;
    double upper = 1.0;
    while (upper < 16.0 &&
           black_scholes_call(spot, strike, maturity, rate, upper).price < market_price) {
        upper *= 2.0;
    }
    if (black_scholes_call(spot, strike, maturity, rate, upper).price < market_price) {
        return std::numeric_limits<double>::quiet_NaN();
    }
    for (int iteration = 0; iteration < 100; ++iteration) {
        const double midpoint = 0.5 * (lower + upper);
        if (black_scholes_call(spot, strike, maturity, rate, midpoint).price < market_price) {
            lower = midpoint;
        } else {
            upper = midpoint;
        }
    }
    return 0.5 * (lower + upper);
}

} // namespace klsv::utils
