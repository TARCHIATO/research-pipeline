#include "kinetic/sph/DensityEngine.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace kinetic::sph {

void DensityEngine::evaluate(const grid::CircularGrid& source, const float h,
                             DensityField& output) const noexcept {
    output.rho.fill(0.0F);
    for (std::size_t target = 0U; target < grid::kWidth; ++target) {
        const std::int32_t target_price = source.priceAtLogical(target);
        float density = 0.0F;
        for (std::size_t source_index = 0U; source_index < grid::kWidth;
             ++source_index) {
            const float distance = static_cast<float>(
                target_price - source.priceAtLogical(source_index));
            density += source.massAtLogical(source_index) *
                       wendlandC2(distance, h);
        }
        output.rho[target] = density;
    }
}

DensityEvaluationResult DensityEngine::evaluateStencil(
    const grid::CircularGrid& source,
    const WendlandC2Stencil& stencil,
    const DensityBoundaryPolicy boundary_policy,
    DensityField& output) const noexcept {
    DensityEvaluationResult result{};
    if (!stencil.valid() || !(stencil.tick_spacing > 0.0F) ||
        !std::isfinite(stencil.tick_spacing)) {
        result.status = DensityEvaluationStatus::InvalidStencil;
        return result;
    }

    std::array<double, grid::kWidth> accumulation{};
    const double spacing = static_cast<double>(stencil.tick_spacing);
    for (std::size_t source_index = 0U; source_index < grid::kWidth;
         ++source_index) {
        const float source_mass_float = source.massAtLogical(source_index);
        if (!std::isfinite(source_mass_float)) {
            result.status = DensityEvaluationStatus::NonFiniteSourceMass;
            return result;
        }
        if (source_mass_float < 0.0F) {
            result.status = DensityEvaluationStatus::NegativeSourceMass;
            return result;
        }
        if (source_mass_float == 0.0F) {
            continue;
        }
        const double source_mass = static_cast<double>(source_mass_float);
        const double source_position =
            static_cast<double>(source.priceAtLogical(source_index)) * spacing;
        result.diagnostics.source_mass += source_mass;
        result.diagnostics.source_first_moment +=
            source_mass * source_position;
        ++result.diagnostics.active_sources;

        const std::size_t left =
            source_index > stencil.support_radius_ticks
                ? source_index - stencil.support_radius_ticks
                : 0U;
        const std::size_t right = std::min(
            grid::kWidth - 1U,
            source_index + stencil.support_radius_ticks);
        const bool support_truncated =
            source_index < stencil.support_radius_ticks ||
            source_index + stencil.support_radius_ticks >= grid::kWidth;
        double available_integral = 0.0;
        for (std::size_t target = left; target <= right; ++target) {
            const std::size_t offset = target >= source_index
                                           ? target - source_index
                                           : source_index - target;
            available_integral +=
                static_cast<double>(stencil.weightAtOffset(offset)) * spacing;
        }
        if (!(available_integral > 0.0) ||
            !std::isfinite(available_integral)) {
            result.status = DensityEvaluationStatus::DegenerateBoundaryWeight;
            return result;
        }
        double contribution_scale = source_mass;
        if (boundary_policy == DensityBoundaryPolicy::RenormalizeSource) {
            contribution_scale /= available_integral;
            if (support_truncated) {
                ++result.diagnostics.boundary_corrected_sources;
            }
        }
        for (std::size_t target = left; target <= right; ++target) {
            const std::size_t offset = target >= source_index
                                           ? target - source_index
                                           : source_index - target;
            accumulation[target] += contribution_scale *
                                    static_cast<double>(
                                        stencil.weightAtOffset(offset));
        }
    }

    DensityField candidate{};
    for (std::size_t target = 0U; target < grid::kWidth; ++target) {
        const double density = accumulation[target];
        if (!std::isfinite(density) || density < 0.0 ||
            density > static_cast<double>(std::numeric_limits<float>::max())) {
            result.status = DensityEvaluationStatus::NonFiniteDensity;
            return result;
        }
        candidate.rho[target] = static_cast<float>(density);
        const double represented_density =
            static_cast<double>(candidate.rho[target]);
        const double position =
            static_cast<double>(source.priceAtLogical(target)) * spacing;
        result.diagnostics.integrated_density +=
            represented_density * spacing;
        result.diagnostics.density_first_moment +=
            represented_density * spacing * position;
    }
    result.diagnostics.signed_mass_error =
        result.diagnostics.integrated_density - result.diagnostics.source_mass;
    result.diagnostics.absolute_mass_error =
        std::fabs(result.diagnostics.signed_mass_error);
    result.diagnostics.relative_mass_error =
        result.diagnostics.source_mass > 0.0
            ? result.diagnostics.absolute_mass_error /
                  result.diagnostics.source_mass
            : result.diagnostics.absolute_mass_error;
    result.diagnostics.first_moment_error =
        result.diagnostics.density_first_moment -
        result.diagnostics.source_first_moment;
    output = candidate;
    result.status = DensityEvaluationStatus::Valid;
    return result;
}

}  // namespace kinetic::sph
