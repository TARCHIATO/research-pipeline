#include "klsv/CraigSneydSolver.hpp"
#include "klsv/utils/AnalyticLiquiditySurfaces.hpp"
#include "klsv/utils/BlackScholes.hpp"

#include <algorithm>
#include <array>
#include <cmath>

#include <gtest/gtest.h>

#if defined(KLSV_HAS_OPENMP)
#include <omp.h>
#endif

namespace {

klsv::KLSVParams constant_variance_params(const double strike, const std::size_t s_nodes = 100U,
                                          const std::size_t v_nodes = 40U,
                                          const std::size_t time_steps = 50U) {
    return {.financial = {.spot = 100.0, .strike = strike, .maturity = 1.0, .rate = 0.03},
            .variance = {.initial_variance = 0.04,
                         .mean_reversion = 2.0,
                         .long_run_variance = 0.04,
                         .vol_of_vol = 0.0,
                         .correlation = 0.0},
            .liquidity = {.sigma0 = 1.0,
                          .epsilon = 1.0,
                          .half_width = 5.0,
                          .sigma_min = 0.25,
                          .sigma_max = 3.0},
            .grid = {.s_nodes = s_nodes, .v_nodes = v_nodes, .time_steps = time_steps}};
}

klsv::SolverResult solve_constant_variance(const klsv::KLSVParams& params) {
    const klsv::utils::ZeroLiquiditySurface surface;
    klsv::CraigSneydSolver solver(params);
    solver.prepare(surface);
    return solver.solve_backward();
}

TEST(FinancialProperties, CallPriceDecreasesWithStrike) {
    std::array<double, 3U> prices{};
    constexpr std::array strikes{90.0, 100.0, 110.0};
    for (std::size_t index = 0U; index < strikes.size(); ++index) {
        prices[index] =
            solve_constant_variance(constant_variance_params(strikes[index], 80U, 30U, 40U))
                .point_estimate.price;
    }
    EXPECT_GT(prices[0U], prices[1U]);
    EXPECT_GT(prices[1U], prices[2U]);
}

TEST(FinancialProperties, PriceAndGreeksRespectCallBounds) {
    const auto params = constant_variance_params(100.0, 200U, 100U, 100U);
    const auto result = solve_constant_variance(params);
    const double lower_bound = std::max(
        0.0, params.financial.spot - params.financial.strike * std::exp(-params.financial.rate *
                                                                        params.financial.maturity));
    EXPECT_GE(result.point_estimate.price, lower_bound);
    EXPECT_LE(result.point_estimate.price, params.financial.spot);
    EXPECT_GE(result.point_estimate.delta, -1.0e-6);
    EXPECT_LE(result.point_estimate.delta, 1.0 + 1.0e-6);
    EXPECT_GT(result.point_estimate.gamma, 0.0);
    EXPECT_FALSE(result.diagnostics.has_negative_prices);
}

TEST(FinancialProperties, FinalGridSatisfiesBoundaryContracts) {
    const auto params = constant_variance_params(100.0, 80U, 30U, 40U);
    const klsv::utils::ZeroLiquiditySurface surface;
    klsv::CraigSneydSolver solver(params);
    solver.prepare(surface);
    const auto result = solver.solve_backward();
    const auto& grid = solver.grid();
    const std::size_t last_s = grid.s_size() - 1U;
    const std::size_t last_v = grid.v_size() - 1U;
    const double expected_upper =
        params.resolved_s_max() -
        params.financial.strike * std::exp(-params.financial.rate * params.financial.maturity);
    for (std::size_t j = 0U; j < grid.v_size(); ++j) {
        EXPECT_DOUBLE_EQ(result.grid_values_t0[grid.index(0U, j)], 0.0);
        EXPECT_NEAR(result.grid_values_t0[grid.index(last_s, j)], expected_upper, 1.0e-12);
    }
    const std::size_t sample_s = grid.s_axis().anchor_index();
    const double last_slope = (result.grid_values_t0[grid.index(sample_s, last_v)] -
                               result.grid_values_t0[grid.index(sample_s, last_v - 1U)]) /
                              (grid.v_axis()[last_v] - grid.v_axis()[last_v - 1U]);
    const double previous_slope = (result.grid_values_t0[grid.index(sample_s, last_v - 1U)] -
                                   result.grid_values_t0[grid.index(sample_s, last_v - 2U)]) /
                                  (grid.v_axis()[last_v - 1U] - grid.v_axis()[last_v - 2U]);
    EXPECT_NEAR(last_slope, previous_slope, 1.0e-10);
}

TEST(FinancialProperties, RefinementImprovesBlackScholesPrice) {
    const auto coarse_params = constant_variance_params(100.0, 60U, 30U, 30U);
    const auto fine_params = constant_variance_params(100.0, 140U, 60U, 80U);
    const auto expected = klsv::utils::black_scholes_call(100.0, 100.0, 1.0, 0.03, 0.2);
    const double coarse_error =
        std::abs(solve_constant_variance(coarse_params).point_estimate.price - expected.price);
    const double fine_error =
        std::abs(solve_constant_variance(fine_params).point_estimate.price - expected.price);
    EXPECT_LT(fine_error, coarse_error);
}

TEST(FinancialProperties, ImpliedVolatilityInvertsBlackScholesPrice) {
    const auto call = klsv::utils::black_scholes_call(100.0, 110.0, 1.5, 0.025, 0.27);
    const double implied =
        klsv::utils::implied_volatility_call(call.price, 100.0, 110.0, 1.5, 0.025);
    EXPECT_NEAR(implied, 0.27, 1.0e-12);
}

TEST(FinancialProperties, BlackScholesHandlesDeterministicAndExpiryLimits) {
    const auto deterministic = klsv::utils::black_scholes_call(100.0, 90.0, 1.0, 0.03, 0.0);
    EXPECT_NEAR(deterministic.price, 100.0 - 90.0 * std::exp(-0.03), 1.0e-14);
    EXPECT_DOUBLE_EQ(deterministic.delta, 1.0);
    EXPECT_DOUBLE_EQ(deterministic.gamma, 0.0);

    const auto expiry = klsv::utils::black_scholes_call(100.0, 100.0, 0.0, 0.03, 0.2);
    EXPECT_DOUBLE_EQ(expiry.price, 0.0);
    EXPECT_DOUBLE_EQ(expiry.delta, 0.5);
    EXPECT_DOUBLE_EQ(expiry.gamma, 0.0);
}

TEST(FinancialProperties, BlackScholesRejectsInvalidDomain) {
    const auto invalid = klsv::utils::black_scholes_call(-1.0, 100.0, 1.0, 0.03, 0.2);
    EXPECT_TRUE(std::isnan(invalid.price));
    EXPECT_TRUE(std::isnan(invalid.delta));
    EXPECT_TRUE(std::isnan(invalid.gamma));
}

TEST(FinancialProperties, ImpliedVolatilityHandlesArbitrageBounds) {
    const double intrinsic = 100.0 - 90.0 * std::exp(-0.03);
    EXPECT_DOUBLE_EQ(klsv::utils::implied_volatility_call(intrinsic, 100.0, 90.0, 1.0, 0.03), 0.0);
    EXPECT_TRUE(
        std::isnan(klsv::utils::implied_volatility_call(intrinsic - 0.01, 100.0, 90.0, 1.0, 0.03)));
    EXPECT_TRUE(std::isnan(klsv::utils::implied_volatility_call(100.0, 100.0, 90.0, 1.0, 0.03)));
}

#if defined(KLSV_HAS_OPENMP)
TEST(FinancialProperties, OpenMPMatchesSequentialResult) {
    const auto params = constant_variance_params(100.0, 80U, 30U, 40U);
    omp_set_num_threads(1);
    const auto sequential = solve_constant_variance(params);
    omp_set_num_threads(std::min(4, omp_get_max_threads()));
    const auto parallel = solve_constant_variance(params);
    EXPECT_NEAR(parallel.point_estimate.price, sequential.point_estimate.price, 1.0e-12);
    EXPECT_NEAR(parallel.point_estimate.delta, sequential.point_estimate.delta, 1.0e-12);
    EXPECT_NEAR(parallel.point_estimate.gamma, sequential.point_estimate.gamma, 1.0e-12);
}
#endif

} // namespace
