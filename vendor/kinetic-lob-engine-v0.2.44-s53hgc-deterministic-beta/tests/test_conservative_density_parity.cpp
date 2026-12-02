#include "kinetic/sph/DensityEngine.h"
#include "kinetic/sph/VectorizedDensityEngine.h"

#include <cassert>
#include <cmath>

int main() {
    using namespace kinetic;
    grid::CircularGrid source{};
    for (std::size_t logical = 0U; logical < grid::kWidth; ++logical) {
        if (logical % 7U == 0U || logical == grid::kWidth - 1U) {
            const float mass =
                static_cast<float>((logical * 17U) % 101U + 1U);
            assert(source.addMass(source.priceAtLogical(logical), mass));
        }
    }
    const sph::WendlandC2Stencil stencil =
        sph::buildWendlandC2Stencil({5.5F, 1.0F, true});
    assert(stencil.valid());

    sph::DensityEngine scalar{};
    sph::DensityField reference{};
    const auto scalar_result = scalar.evaluateStencil(
        source, stencil, sph::DensityBoundaryPolicy::RenormalizeSource,
        reference);
    assert(scalar_result.valid());

    sph::VectorizedDensityEngine vectorized{};
    sph::ConservativeDensitySoA prepared{};
    const auto preparation = vectorized.prepareStencil(
        source, stencil, sph::DensityBoundaryPolicy::RenormalizeSource,
        prepared);
    assert(preparation.valid());
    sph::DensityField candidate{};
    const auto vector_result =
        vectorized.evaluatePreparedStencil(prepared, stencil, candidate);
    assert(vector_result.valid());
    for (std::size_t index = 0U; index < grid::kWidth; ++index) {
        const float tolerance =
            2.0e-5F * (1.0F + std::fabs(reference.rho[index]));
        assert(std::fabs(candidate.rho[index] - reference.rho[index]) <=
               tolerance);
    }
    assert(vector_result.massConserved(1.0e-3, 1.0e-6));
    assert(std::fabs(vector_result.diagnostics.source_mass -
                     scalar_result.diagnostics.source_mass) < 1.0e-9);
    assert(vector_result.diagnostics.boundary_corrected_sources ==
           scalar_result.diagnostics.boundary_corrected_sources);

    grid::CircularGrid invalid{};
    assert(invalid.addMass(0, -2.0F));
    sph::ConservativeDensitySoA unchanged{};
    unchanged.effective_masses.fill(7.0F);
    assert(vectorized
               .prepareStencil(invalid, stencil,
                               sph::DensityBoundaryPolicy::RenormalizeSource,
                               unchanged)
               .status == sph::DensityEvaluationStatus::NegativeSourceMass);
    assert(unchanged.effective_masses[0U] == 7.0F);
    return 0;
}
