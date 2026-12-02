#include "kinetic/sph/DensityEngine.h"

#include <cassert>
#include <cmath>

int main() {
    using namespace kinetic;
    const sph::WendlandC2Stencil stencil =
        sph::buildWendlandC2Stencil({4.0F, 1.0F, true});
    assert(stencil.valid());

    grid::CircularGrid source{};
    assert(source.addMass(0, 10.0F));
    assert(source.addMass(source.originTick(), 5.0F));
    sph::DensityEngine engine{};
    sph::DensityField conservative{};
    const auto corrected = engine.evaluateStencil(
        source, stencil, sph::DensityBoundaryPolicy::RenormalizeSource,
        conservative);
    assert(corrected.valid());
    assert(corrected.diagnostics.source_mass == 15.0);
    assert(corrected.diagnostics.active_sources == 2U);
    assert(corrected.diagnostics.boundary_corrected_sources == 1U);
    assert(corrected.massConserved(2.0e-6, 2.0e-7));
    assert(std::isfinite(corrected.diagnostics.first_moment_error));

    sph::DensityField truncated{};
    const auto uncorrected = engine.evaluateStencil(
        source, stencil, sph::DensityBoundaryPolicy::Truncate, truncated);
    assert(uncorrected.valid());
    assert(uncorrected.diagnostics.integrated_density <
           uncorrected.diagnostics.source_mass);
    assert(uncorrected.diagnostics.absolute_mass_error >
           corrected.diagnostics.absolute_mass_error);

    grid::CircularGrid invalid_source{};
    assert(invalid_source.addMass(0, -1.0F));
    sph::DensityField unchanged{};
    unchanged.rho.fill(7.0F);
    assert(engine
               .evaluateStencil(
                   invalid_source, stencil,
                   sph::DensityBoundaryPolicy::RenormalizeSource, unchanged)
               .status == sph::DensityEvaluationStatus::NegativeSourceMass);
    assert(unchanged.rho[0U] == 7.0F);

    sph::WendlandC2Stencil invalid_stencil{};
    assert(engine
               .evaluateStencil(source, invalid_stencil,
                                sph::DensityBoundaryPolicy::RenormalizeSource,
                                unchanged)
               .status == sph::DensityEvaluationStatus::InvalidStencil);
    return 0;
}
