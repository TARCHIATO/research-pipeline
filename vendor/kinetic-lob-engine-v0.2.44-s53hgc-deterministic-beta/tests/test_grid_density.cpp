#include "kinetic/grid/CircularGrid.h"
#include "kinetic/sph/DensityEngine.h"

#include <cassert>
#include <cmath>

int main() {
    kinetic::grid::CircularGrid grid{};
    assert(grid.originTick() == -128);
    assert(grid.indexForPrice(-128) != kinetic::grid::kWidth);
    assert(grid.indexForPrice(127) != kinetic::grid::kWidth);
    assert(grid.indexForPrice(128) == kinetic::grid::kWidth);
    const std::uint64_t initial_revision = grid.revision();
    assert(initial_revision != 0U);
    assert(grid.addMass(-127, 0.0F));
    assert(grid.revision() == initial_revision);
    assert(grid.addMass(-127, 4.0F));
    assert(grid.revision() == initial_revision + 1U);
    assert(grid.massAt(-127) == 4.0F);

    const std::uint64_t before_recenter = grid.revision();
    grid.recenter(1);
    assert(grid.revision() == before_recenter + 1U);
    assert(grid.originTick() == -127);
    assert(grid.massAt(-127) == 4.0F);
    assert(grid.addMass(128, 5.0F));
    assert(grid.massAt(128) == 5.0F);
    grid.recenter(-1);
    assert(grid.originTick() == -129);
    assert(grid.massAt(128) == 0.0F);
    grid.recenter(500);
    assert(grid.massAtLogical(0U) == 0.0F);

    kinetic::grid::CircularGrid source{};
    assert(source.addMass(0, 10.0F));
    kinetic::sph::DensityEngine engine{};
    kinetic::sph::DensityField field{};
    engine.evaluate(source, 4.0F, field);
    assert(field.rho[128U] > 0.0F);
    assert(std::isfinite(field.rho[128U]));
    assert(kinetic::sph::wendlandC2(8.0F, 4.0F) == 0.0F);
    return 0;
}
