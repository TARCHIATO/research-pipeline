#include "klsv/CraigSneydSolver.hpp"
#include "klsv/utils/AnalyticLiquiditySurfaces.hpp"
#include "klsv/utils/BlackScholes.hpp"

#include <cmath>

#include <gtest/gtest.h>

namespace {

klsv::KLSVParams solver_params() {
    return {.financial = {.spot = 100.0, .strike = 100.0, .maturity = 1.0, .rate = 0.03},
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
            .grid = {.s_nodes = 60U, .v_nodes = 30U, .time_steps = 20U}};
}

TEST(CraigSneydSolver, RequiresPreparation) {
    klsv::CraigSneydSolver solver(solver_params());
    EXPECT_THROW(static_cast<void>(solver.solve_backward()), std::logic_error);
}

TEST(CraigSneydSolver, RunsRannacherThenCraigSneyd) {
    klsv::CraigSneydSolver solver(solver_params());
    const klsv::utils::ZeroLiquiditySurface surface;
    solver.prepare(surface);
    const auto result = solver.solve_backward();
    EXPECT_EQ(result.grid_values_t0.size(), solver.grid().size());
    EXPECT_EQ(result.diagnostics.global_time_steps, 20U);
    EXPECT_EQ(result.diagnostics.rannacher_half_steps, 4U);
    EXPECT_EQ(result.diagnostics.craig_sneyd_steps, 18U);
    EXPECT_EQ(result.diagnostics.aligned_allocations_in_time_loop, 0U);
    EXPECT_TRUE(std::isfinite(result.point_estimate.price));
    EXPECT_TRUE(std::isfinite(result.point_estimate.delta));
    EXPECT_TRUE(std::isfinite(result.point_estimate.gamma));
    EXPECT_GT(result.point_estimate.price, 0.0);
    EXPECT_FALSE(result.diagnostics.has_negative_prices);
}

TEST(CraigSneydSolver, RecoversBlackScholesAtAdrResolution) {
    auto params = solver_params();
    params.grid = {.s_nodes = 200U, .v_nodes = 100U, .time_steps = 100U};
    klsv::CraigSneydSolver solver(params);
    const klsv::utils::ZeroLiquiditySurface surface;
    solver.prepare(surface);
    const auto result = solver.solve_backward();
    const auto expected = klsv::utils::black_scholes_call(
        params.financial.spot, params.financial.strike, params.financial.maturity,
        params.financial.rate, std::sqrt(params.variance.initial_variance));
    const double relative_error =
        std::abs(result.point_estimate.price - expected.price) / expected.price;
    EXPECT_LE(relative_error, 1.0e-4);
    EXPECT_NEAR(result.point_estimate.delta, expected.delta, 2.0e-3);
    EXPECT_NEAR(result.point_estimate.gamma, expected.gamma, 2.0e-4);
}

TEST(CraigSneydSolver, RepeatedSolveIsDeterministicAndAllocationFree) {
    auto params = solver_params();
    params.grid = {.s_nodes = 60U, .v_nodes = 30U, .time_steps = 20U};
    klsv::CraigSneydSolver solver(params);
    const klsv::utils::ZeroLiquiditySurface surface;
    solver.prepare(surface);
    const auto first = solver.solve_backward();
    const auto second = solver.solve_backward();
    EXPECT_DOUBLE_EQ(first.point_estimate.price, second.point_estimate.price);
    EXPECT_DOUBLE_EQ(first.point_estimate.delta, second.point_estimate.delta);
    EXPECT_DOUBLE_EQ(first.point_estimate.gamma, second.point_estimate.gamma);
    EXPECT_EQ(first.diagnostics.aligned_allocations_in_time_loop, 0U);
    EXPECT_EQ(second.diagnostics.aligned_allocations_in_time_loop, 0U);
}

} // namespace
