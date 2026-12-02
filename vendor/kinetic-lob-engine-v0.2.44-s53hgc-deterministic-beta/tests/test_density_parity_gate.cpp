#include "kinetic/sph/DensityParityGate.h"

#include <cassert>
#include <limits>

int main() {
    using namespace kinetic::sph;
    DensityField reference{};
    DensityField candidate{};
    for (std::size_t index = 0U; index < kinetic::grid::kWidth; ++index) {
        reference.rho[index] = static_cast<float>(index) * 0.25F;
        candidate.rho[index] = reference.rho[index] + 1.0e-6F;
    }
    DensityEvaluationResult reference_diagnostics{};
    reference_diagnostics.status = DensityEvaluationStatus::Valid;
    reference_diagnostics.diagnostics.integrated_density = 100.0;
    reference_diagnostics.diagnostics.density_first_moment = 200.0;
    DensityEvaluationResult candidate_diagnostics = reference_diagnostics;
    candidate_diagnostics.diagnostics.integrated_density = 100.000001;
    candidate_diagnostics.diagnostics.density_first_moment = 200.00001;
    DensityParityBudget budget{};
    const auto accepted = evaluateDensityParity(
        reference, reference_diagnostics, candidate, candidate_diagnostics,
        budget);
    assert(accepted.accepted);
    assert(accepted.compared_cells == kinetic::grid::kWidth);
    assert(accepted.violating_cells == 0U);
    assert(accepted.maximum_absolute_error > 0.0);

    candidate.rho[17U] += 1.0F;
    const auto rejected = evaluateDensityParity(
        reference, reference_diagnostics, candidate, candidate_diagnostics,
        budget);
    assert(!rejected.accepted);
    assert(rejected.violating_cells == 1U);
    assert(rejected.worst_absolute_index == 17U);

    candidate = reference;
    candidate.rho[4U] = std::numeric_limits<float>::infinity();
    const auto non_finite = evaluateDensityParity(
        reference, reference_diagnostics, candidate, candidate_diagnostics,
        budget);
    assert(!non_finite.accepted);
    assert(non_finite.non_finite_cells == 1U);

    candidate = reference;
    candidate_diagnostics.diagnostics.integrated_density = 101.0;
    assert(!evaluateDensityParity(reference, reference_diagnostics, candidate,
                                  candidate_diagnostics, budget)
                .accepted);
    return 0;
}
