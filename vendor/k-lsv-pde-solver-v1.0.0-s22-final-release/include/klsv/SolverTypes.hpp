#pragma once

#include "klsv/AlignedAllocator.hpp"

#include <cstddef>

namespace klsv {

/** Price and spot Greeks evaluated at (S0,v0). */
struct InterpolatedResult {
    double price{}; ///< European call price.
    double delta{}; ///< First spot derivative.
    double gamma{}; ///< Second spot derivative.
};

/** Runtime and numerical health information for one resolution. */
struct SolverDiagnostics {
    double execution_time_ms{};                     ///< Time spent inside the PDE time loop.
    std::size_t global_time_steps{};                ///< Configured number of global steps.
    std::size_t rannacher_half_steps{};             ///< Executed implicit half-steps.
    std::size_t craig_sneyd_steps{};                ///< Executed Craig-Sneyd steps.
    std::size_t upwind_switches{};                  ///< Local centered-to-upwind transitions.
    std::size_t aligned_allocations_in_time_loop{}; ///< Must remain zero.
    bool has_negative_prices{};   ///< True below the contractual negative tolerance.
    double most_negative_price{}; ///< Minimum grid value, capped above by zero.
};

/** Complete solver output at valuation time. */
struct SolverResult {
    AlignedVector<double> grid_values_t0; ///< Flattened row-major grid at t=0.
    InterpolatedResult point_estimate;    ///< Price and Greeks at (S0,v0).
    SolverDiagnostics diagnostics;        ///< Runtime and stability counters.
};

} // namespace klsv
