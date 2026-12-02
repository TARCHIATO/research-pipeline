#include "kinetic/sph/DensityEngine.h"
#include "kinetic/sph/VectorizedDensityEngine.h"

#include <cassert>
#include <cmath>

int main() {
    kinetic::grid::CircularGrid source{};
    assert(source.addMass(-3, 10.0F));
    assert(source.addMass(5, 2.0F));
    kinetic::sph::DensityField reference{};
    kinetic::sph::DensityField candidate{};
    kinetic::sph::DensityEngine scalar;
    kinetic::sph::VectorizedDensityEngine vectorized;
    scalar.evaluate(source, 4.0F, reference);
    vectorized.evaluate(source, 4.0F, candidate);
    for (std::size_t i = 0U; i < kinetic::grid::kWidth; ++i) {
        assert(std::isfinite(candidate.rho[i]));
        assert(std::fabs(candidate.rho[i] - reference.rho[i]) < 1.0e-5F);
    }
    kinetic::sph::DensitySoA prepared{};
    vectorized.prepare(source, prepared);
    vectorized.evaluatePrepared(prepared, 4.0F, candidate);
    for (std::size_t i = 0U; i < kinetic::grid::kWidth; ++i) {
        assert(std::fabs(candidate.rho[i] - reference.rho[i]) < 1.0e-5F);
    }
    return 0;
}
