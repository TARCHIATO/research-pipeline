#pragma once

#include "kinetic/grid/CircularGrid.h"
#include "kinetic/sph/WendlandC2Kernel.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace kinetic::sph {

struct DensityField final {
    std::array<float, grid::kWidth> rho{};
};

enum class DensityBoundaryPolicy : std::uint8_t {
    Truncate = 0,
    RenormalizeSource = 1,
};

enum class DensityEvaluationStatus : std::uint8_t {
    Valid = 0,
    InvalidStencil = 1,
    NonFiniteSourceMass = 2,
    NegativeSourceMass = 3,
    DegenerateBoundaryWeight = 4,
    NonFiniteDensity = 5,
};

struct DensityDiagnostics final {
    double source_mass{};
    double integrated_density{};
    double signed_mass_error{};
    double absolute_mass_error{};
    double relative_mass_error{};
    double source_first_moment{};
    double density_first_moment{};
    double first_moment_error{};
    std::uint64_t active_sources{};
    std::uint64_t boundary_corrected_sources{};
};

struct DensityEvaluationResult final {
    DensityEvaluationStatus status{DensityEvaluationStatus::InvalidStencil};
    DensityDiagnostics diagnostics{};

    [[nodiscard]] bool valid() const noexcept {
        return status == DensityEvaluationStatus::Valid;
    }

    [[nodiscard]] bool massConserved(const double absolute_tolerance,
                                     const double relative_tolerance) const
        noexcept {
        return valid() &&
               (diagnostics.absolute_mass_error <= absolute_tolerance ||
                diagnostics.relative_mass_error <= relative_tolerance);
    }
};

/** Scalar bounded-grid density reference used to qualify accelerated density paths. */
class DensityEngine final {
public:
    // Reference scalar evaluation. It is intentionally simple and is not the
    // production SIMD kernel.
    void evaluate(const grid::CircularGrid& source, float h,
                  DensityField& output) const noexcept;

    [[nodiscard]] DensityEvaluationResult evaluateStencil(
        const grid::CircularGrid& source,
        const WendlandC2Stencil& stencil,
        DensityBoundaryPolicy boundary_policy,
        DensityField& output) const noexcept;
};

}  // namespace kinetic::sph
