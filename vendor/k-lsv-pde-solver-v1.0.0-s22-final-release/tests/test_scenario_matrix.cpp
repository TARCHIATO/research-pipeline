#include "klsv/CraigSneydSolver.hpp"
#include "klsv/utils/AnalyticLiquiditySurfaces.hpp"
#include "klsv/utils/BlackScholes.hpp"
#include "klsv/utils/TabulatedLiquiditySurface.hpp"

#include <algorithm>
#include <array>
#include <cmath>

#include <gtest/gtest.h>

namespace {

klsv::KLSVParams scenario_params() {
    return {.financial = {.spot = 100.0, .strike = 100.0, .maturity = 1.0, .rate = 0.03},
            .variance = {.initial_variance = 0.04,
                         .mean_reversion = 2.0,
                         .long_run_variance = 0.04,
                         .vol_of_vol = 0.3,
                         .correlation = -0.7},
            .liquidity = {.sigma0 = 1.0,
                          .epsilon = 1.0,
                          .half_width = 5.0,
                          .sigma_min = 0.25,
                          .sigma_max = 3.0},
            .grid = {.s_nodes = 70U, .v_nodes = 35U, .time_steps = 30U}};
}

TEST(ScenarioMatrix, OffStrikeSpotInterpolationRecoversBlackScholes) {
    auto params = scenario_params();
    params.financial.spot = 107.3;
    params.variance.vol_of_vol = 0.0;
    params.variance.correlation = 0.0;
    params.grid = {.s_nodes = 200U, .v_nodes = 60U, .time_steps = 100U};

    const klsv::utils::ZeroLiquiditySurface surface;
    klsv::CraigSneydSolver solver(params);
    solver.prepare(surface);
    const auto result = solver.solve_backward();
    const auto expected = klsv::utils::black_scholes_call(
        params.financial.spot, params.financial.strike, params.financial.maturity,
        params.financial.rate, std::sqrt(params.variance.initial_variance));

    EXPECT_LT(std::abs(result.point_estimate.price - expected.price) / expected.price, 3.0e-4);
    EXPECT_NEAR(result.point_estimate.delta, expected.delta, 2.0e-3);
    EXPECT_NEAR(result.point_estimate.gamma, expected.gamma, 3.0e-4);
}

TEST(ScenarioMatrix, RepresentativeKlsvRegimesRemainFinite) {
    struct Regime {
        double correlation;
        double vol_of_vol;
        double rate;
    };
    constexpr std::array regimes{Regime{-0.9, 0.15, -0.01}, Regime{-0.7, 0.60, 0.03},
                                 Regime{0.0, 0.30, 0.08}, Regime{0.9, 0.45, 0.03}};
    const klsv::utils::GaussianLiquiditySurface surface(100.0, 15.0, 0.05, 0.0, 400.0);

    for (const auto& regime : regimes) {
        auto params = scenario_params();
        params.financial.rate = regime.rate;
        params.variance.correlation = regime.correlation;
        params.variance.vol_of_vol = regime.vol_of_vol;
        klsv::CraigSneydSolver solver(params);
        solver.prepare(surface);
        const auto result = solver.solve_backward();

        EXPECT_TRUE(std::isfinite(result.point_estimate.price));
        EXPECT_TRUE(std::isfinite(result.point_estimate.delta));
        EXPECT_TRUE(std::isfinite(result.point_estimate.gamma));
        EXPECT_EQ(result.diagnostics.aligned_allocations_in_time_loop, 0U);
        EXPECT_EQ(result.diagnostics.rannacher_half_steps, 4U);
        EXPECT_EQ(result.diagnostics.craig_sneyd_steps, params.grid.time_steps - 2U);
        EXPECT_TRUE(std::all_of(result.grid_values_t0.begin(), result.grid_values_t0.end(),
                                [](const double value) { return std::isfinite(value); }));

        const double minimum =
            *std::min_element(result.grid_values_t0.begin(), result.grid_values_t0.end());
        EXPECT_DOUBLE_EQ(result.diagnostics.most_negative_price, std::min(0.0, minimum));
        EXPECT_EQ(result.diagnostics.has_negative_prices,
                  minimum < -1.0e-12 * params.financial.strike);
    }
}

TEST(ScenarioMatrix, PrepareCanReplaceTheLiquiditySurface) {
    const auto params = scenario_params();
    const klsv::utils::ZeroLiquiditySurface zero_surface;
    const klsv::utils::GaussianLiquiditySurface gaussian_surface(100.0, 15.0, 0.05, 0.0,
                                                                 params.resolved_s_max());
    klsv::CraigSneydSolver solver(params);

    solver.prepare(zero_surface);
    const auto zero_result = solver.solve_backward();
    solver.prepare(gaussian_surface);
    const auto gaussian_result = solver.solve_backward();
    const auto repeated_result = solver.solve_backward();

    EXPECT_NE(zero_result.point_estimate.price, gaussian_result.point_estimate.price);
    EXPECT_DOUBLE_EQ(gaussian_result.point_estimate.price, repeated_result.point_estimate.price);
    EXPECT_EQ(gaussian_result.diagnostics.aligned_allocations_in_time_loop, 0U);
    EXPECT_EQ(repeated_result.diagnostics.aligned_allocations_in_time_loop, 0U);
}

TEST(ScenarioMatrix, TabulatedLiquiditySurfaceDrivesThePde) {
    const auto params = scenario_params();
    constexpr std::array prices{0.0, 80.0, 100.0, 120.0, 400.0};
    constexpr std::array times{0.0, 0.5, 1.0};
    constexpr std::array density{0.01, 0.03, 0.06, 0.03, 0.01, 0.02, 0.04, 0.08,
                                 0.04, 0.02, 0.01, 0.03, 0.06, 0.03, 0.01};
    const klsv::utils::TabulatedLiquiditySurface surface(prices, times, density);
    klsv::CraigSneydSolver solver(params);
    solver.prepare(surface);
    const auto result = solver.solve_backward();

    EXPECT_TRUE(std::isfinite(result.point_estimate.price));
    EXPECT_GT(result.point_estimate.price, 0.0);
    EXPECT_EQ(result.diagnostics.aligned_allocations_in_time_loop, 0U);
}

TEST(ScenarioMatrix, ZeroInitialVarianceUsesTheDegenerateBoundary) {
    auto params = scenario_params();
    params.variance.initial_variance = 0.0;
    const klsv::utils::ZeroLiquiditySurface surface;
    klsv::CraigSneydSolver solver(params);
    EXPECT_EQ(solver.grid().v_axis().anchor_index(), 0U);
    solver.prepare(surface);
    const auto result = solver.solve_backward();

    EXPECT_TRUE(std::isfinite(result.point_estimate.price));
    EXPECT_TRUE(std::isfinite(result.point_estimate.delta));
    EXPECT_TRUE(std::isfinite(result.point_estimate.gamma));
    EXPECT_GT(result.point_estimate.price, 0.0);
    EXPECT_EQ(result.diagnostics.aligned_allocations_in_time_loop, 0U);
}

} // namespace
