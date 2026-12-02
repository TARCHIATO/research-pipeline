#pragma once

#include "kinetic/sph/DensityEngine.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace kinetic::sph {

struct DensityParityBudget final {
    double absolute_cell_tolerance{1.0e-5};
    double relative_cell_tolerance{1.0e-5};
    double relative_floor{1.0e-12};
    double mass_tolerance{1.0e-6};
    double first_moment_tolerance{1.0e-4};
};

struct DensityParityResult final {
    bool accepted{false};
    std::uint64_t compared_cells{};
    std::uint64_t violating_cells{};
    std::uint64_t non_finite_cells{};
    std::size_t worst_absolute_index{};
    std::size_t worst_relative_index{};
    double maximum_absolute_error{};
    double maximum_relative_error{};
    double l1_error{};
    double l2_error{};
    double integrated_density_error{};
    double first_moment_error{};
};

[[nodiscard]] inline DensityParityResult evaluateDensityParity(
    const DensityField& reference,
    const DensityEvaluationResult& reference_diagnostics,
    const DensityField& candidate,
    const DensityEvaluationResult& candidate_diagnostics,
    const DensityParityBudget& budget) noexcept {
    DensityParityResult result{};
    double squared_error_sum = 0.0;
    for (std::size_t index = 0U; index < grid::kWidth; ++index) {
        const double expected = static_cast<double>(reference.rho[index]);
        const double actual = static_cast<double>(candidate.rho[index]);
        ++result.compared_cells;
        if (!std::isfinite(expected) || !std::isfinite(actual)) {
            ++result.non_finite_cells;
            ++result.violating_cells;
            continue;
        }
        const double absolute_error = std::fabs(actual - expected);
        const double denominator =
            std::max(std::fabs(expected), budget.relative_floor);
        const double relative_error = absolute_error / denominator;
        result.l1_error += absolute_error;
        squared_error_sum += absolute_error * absolute_error;
        if (absolute_error > result.maximum_absolute_error) {
            result.maximum_absolute_error = absolute_error;
            result.worst_absolute_index = index;
        }
        if (relative_error > result.maximum_relative_error) {
            result.maximum_relative_error = relative_error;
            result.worst_relative_index = index;
        }
        if (absolute_error > budget.absolute_cell_tolerance &&
            relative_error > budget.relative_cell_tolerance) {
            ++result.violating_cells;
        }
    }
    result.l2_error = std::sqrt(squared_error_sum);
    result.integrated_density_error = std::fabs(
        candidate_diagnostics.diagnostics.integrated_density -
        reference_diagnostics.diagnostics.integrated_density);
    result.first_moment_error = std::fabs(
        candidate_diagnostics.diagnostics.density_first_moment -
        reference_diagnostics.diagnostics.density_first_moment);
    result.accepted = reference_diagnostics.valid() &&
                      candidate_diagnostics.valid() &&
                      result.non_finite_cells == 0U &&
                      result.violating_cells == 0U &&
                      result.integrated_density_error <=
                          budget.mass_tolerance &&
                      result.first_moment_error <=
                          budget.first_moment_tolerance;
    return result;
}

}  // namespace kinetic::sph
