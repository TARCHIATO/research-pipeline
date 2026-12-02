#include "klsv/CraigSneydSolver.hpp"
#include "klsv/KLSVParams.hpp"
#include "klsv/utils/AnalyticLiquiditySurfaces.hpp"
#include "klsv/utils/BlackScholes.hpp"

#include <array>
#include <iomanip>
#include <iostream>

namespace {

void print_result(const char* label, const klsv::SolverResult& result) {
    std::cout << label << '\n'
              << "  price: " << result.point_estimate.price << '\n'
              << "  delta: " << result.point_estimate.delta << '\n'
              << "  gamma: " << result.point_estimate.gamma << '\n'
              << "  PDE kernel: " << result.diagnostics.execution_time_ms << " ms\n"
              << "  upwind switches: " << result.diagnostics.upwind_switches << '\n'
              << "  time-loop aligned allocations: "
              << result.diagnostics.aligned_allocations_in_time_loop << '\n'
              << "  most negative grid value: " << result.diagnostics.most_negative_price << "\n\n";
}

} // namespace

int main() {
    const klsv::KLSVParams params{
        .financial = {.spot = 100.0, .strike = 100.0, .maturity = 1.0, .rate = 0.03},
        .variance = {.initial_variance = 0.04,
                     .mean_reversion = 2.0,
                     .long_run_variance = 0.04,
                     .vol_of_vol = 0.3,
                     .correlation = -0.7},
        .liquidity =
            {.sigma0 = 1.0, .epsilon = 1.0, .half_width = 5.0, .sigma_min = 0.25, .sigma_max = 3.0},
        .grid = {}};
    std::cout << std::fixed << std::setprecision(8);

    const klsv::utils::ZeroLiquiditySurface zero_surface;
    auto baseline_params = params;
    baseline_params.variance.vol_of_vol = 0.0;
    baseline_params.variance.correlation = 0.0;
    klsv::CraigSneydSolver baseline_solver(baseline_params);
    baseline_solver.prepare(zero_surface);
    const auto baseline = baseline_solver.solve_backward();
    print_result("Scenario 1 - zero LOB density", baseline);

    const auto analytic =
        klsv::utils::black_scholes_call(params.financial.spot, params.financial.strike,
                                        params.financial.maturity, params.financial.rate,
                                        params.liquidity.sigma0 / params.liquidity.epsilon *
                                            std::sqrt(params.variance.initial_variance));
    std::cout << "Black-Scholes oracle\n"
              << "  price: " << analytic.price << '\n'
              << "  delta: " << analytic.delta << '\n'
              << "  gamma: " << analytic.gamma << '\n'
              << "  relative price error: "
              << std::abs(baseline.point_estimate.price - analytic.price) / analytic.price
              << "\n\n";

    const klsv::utils::GaussianLiquiditySurface gaussian_surface(
        params.financial.strike, 15.0, 0.05, 0.0, params.resolved_s_max());
    klsv::CraigSneydSolver lob_solver(params);
    lob_solver.prepare(gaussian_surface);
    const auto lob_result = lob_solver.solve_backward();
    print_result("Scenario 2 - Gaussian LOB density", lob_result);

    std::cout << "K-LSV implied-volatility deformation\n"
              << "  strike    no-LOB IV    Gaussian IV    shift (bp)\n";
    constexpr std::array strikes{80.0, 90.0, 100.0, 110.0, 120.0};
    for (const double strike : strikes) {
        auto strike_params = params;
        strike_params.financial.strike = strike;
        strike_params.grid.s_max = 4.0 * strike;

        klsv::CraigSneydSolver no_lob_solver(strike_params);
        no_lob_solver.prepare(zero_surface);
        const auto no_lob = no_lob_solver.solve_backward();

        const klsv::utils::GaussianLiquiditySurface strike_surface(
            params.financial.spot, 15.0, 0.05, 0.0, strike_params.resolved_s_max());
        klsv::CraigSneydSolver gaussian_solver(strike_params);
        gaussian_solver.prepare(strike_surface);
        const auto gaussian = gaussian_solver.solve_backward();

        const double no_lob_iv = klsv::utils::implied_volatility_call(
            no_lob.point_estimate.price, strike_params.financial.spot, strike,
            strike_params.financial.maturity, strike_params.financial.rate);
        const double gaussian_iv = klsv::utils::implied_volatility_call(
            gaussian.point_estimate.price, strike_params.financial.spot, strike,
            strike_params.financial.maturity, strike_params.financial.rate);
        std::cout << "  " << std::setw(6) << strike << "    " << std::setw(9) << no_lob_iv << "    "
                  << std::setw(11) << gaussian_iv << "    " << std::setw(10)
                  << 10000.0 * (gaussian_iv - no_lob_iv) << '\n';
    }
    return 0;
}
