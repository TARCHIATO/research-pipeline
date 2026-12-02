#include <klsv/KLSVParams.hpp>

#include <iostream>

int main() {
    klsv::KLSVParams params{
        .financial = {.spot = 100.0, .strike = 100.0, .maturity = 1.0, .rate = 0.03},
        .variance = {.initial_variance = 0.04,
                     .mean_reversion = 2.0,
                     .long_run_variance = 0.04,
                     .vol_of_vol = 0.3,
                     .correlation = -0.7},
        .liquidity =
            {.sigma0 = 1.0, .epsilon = 1.0, .half_width = 5.0, .sigma_min = 0.25, .sigma_max = 3.0},
        .grid = {}};
    params.validate();

    std::cout << "klsv::pde package available\n";
    return 0;
}
