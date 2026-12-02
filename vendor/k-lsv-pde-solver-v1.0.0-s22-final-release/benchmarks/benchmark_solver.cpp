#include "klsv/CraigSneydSolver.hpp"
#include "klsv/KLSVParams.hpp"
#include "klsv/utils/AnalyticLiquiditySurfaces.hpp"

#include <algorithm>
#include <array>
#include <iomanip>
#include <iostream>
#include <numeric>

int main() {
    constexpr std::size_t repetitions = 5U;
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
    const klsv::utils::GaussianLiquiditySurface surface(params.financial.strike, 15.0, 0.05, 0.0,
                                                        params.resolved_s_max());
    klsv::CraigSneydSolver solver(params);
    solver.prepare(surface);

    static_cast<void>(solver.solve_backward());
    std::array<double, repetitions> timings{};
    double price = 0.0;
    for (std::size_t iteration = 0U; iteration < repetitions; ++iteration) {
        const auto result = solver.solve_backward();
        timings[iteration] = result.diagnostics.execution_time_ms;
        price = result.point_estimate.price;
        if (result.diagnostics.aligned_allocations_in_time_loop != 0U) {
            std::cerr << "allocation detected in PDE time loop\n";
            return 1;
        }
    }

    std::sort(timings.begin(), timings.end());
    const double mean =
        std::accumulate(timings.begin(), timings.end(), 0.0) / static_cast<double>(timings.size());
    std::cout << std::fixed << std::setprecision(6)
              << "scenario,s_nodes,v_nodes,time_steps,repetitions,price,min_ms,median_ms,mean_ms,"
                 "max_ms\n"
              << "klsv-gaussian," << params.grid.s_nodes << ',' << params.grid.v_nodes << ','
              << params.grid.time_steps << ',' << repetitions << ',' << price << ','
              << timings.front() << ',' << timings[timings.size() / 2U] << ',' << mean << ','
              << timings.back() << '\n';
    return 0;
}
