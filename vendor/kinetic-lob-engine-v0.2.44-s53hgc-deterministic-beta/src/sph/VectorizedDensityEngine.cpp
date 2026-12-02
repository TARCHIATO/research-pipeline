#include "kinetic/sph/VectorizedDensityEngine.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

#if defined(KINETIC_ENABLE_AVX512)
#include <immintrin.h>
#endif

namespace kinetic::sph {

DensityBackend VectorizedDensityEngine::backend() noexcept {
#if defined(KINETIC_ENABLE_AVX512) && defined(__AVX512F__)
    return DensityBackend::Avx512;
#else
    return DensityBackend::ScalarFallback;
#endif
}

void VectorizedDensityEngine::evaluate(const grid::CircularGrid& source,
                                       const float h,
                                       DensityField& output) const noexcept {
    DensitySoA prepared{};
    prepare(source, prepared);
    evaluatePrepared(prepared, h, output);
}

void VectorizedDensityEngine::prepare(const grid::CircularGrid& source,
                                      DensitySoA& prepared) const noexcept {
    for (std::size_t i = 0U; i < grid::kWidth; ++i) {
        prepared.masses[i] = source.massAtLogical(i);
        prepared.positions[i] = static_cast<float>(source.priceAtLogical(i));
    }
}

DensityPreparationResult VectorizedDensityEngine::prepareStencil(
    const grid::CircularGrid& source,
    const WendlandC2Stencil& stencil,
    const DensityBoundaryPolicy boundary_policy,
    ConservativeDensitySoA& prepared) const noexcept {
    DensityPreparationResult result{};
    if (!stencil.valid() || !(stencil.tick_spacing > 0.0F) ||
        !std::isfinite(stencil.tick_spacing)) {
        return result;
    }
    ConservativeDensitySoA candidate{};
    const double spacing = static_cast<double>(stencil.tick_spacing);
    for (std::size_t source_index = 0U; source_index < grid::kWidth;
         ++source_index) {
        const float mass = source.massAtLogical(source_index);
        if (!std::isfinite(mass)) {
            result.status = DensityEvaluationStatus::NonFiniteSourceMass;
            return result;
        }
        if (mass < 0.0F) {
            result.status = DensityEvaluationStatus::NegativeSourceMass;
            return result;
        }
        candidate.positions[source_index] = static_cast<float>(
            static_cast<double>(source.priceAtLogical(source_index)) * spacing);
        if (mass == 0.0F) {
            continue;
        }
        const std::size_t left =
            source_index > stencil.support_radius_ticks
                ? source_index - stencil.support_radius_ticks
                : 0U;
        const std::size_t right = std::min(
            grid::kWidth - 1U,
            source_index + stencil.support_radius_ticks);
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
        const double effective_mass =
            boundary_policy == DensityBoundaryPolicy::RenormalizeSource
                ? static_cast<double>(mass) / available_integral
                : static_cast<double>(mass);
        if (!std::isfinite(effective_mass) ||
            effective_mass >
                static_cast<double>(std::numeric_limits<float>::max())) {
            result.status = DensityEvaluationStatus::NonFiniteDensity;
            return result;
        }
        candidate.effective_masses[source_index] =
            static_cast<float>(effective_mass);
        candidate.source_diagnostics.source_mass +=
            static_cast<double>(mass);
        candidate.source_diagnostics.source_first_moment +=
            static_cast<double>(mass) *
            static_cast<double>(candidate.positions[source_index]);
        ++candidate.source_diagnostics.active_sources;
        if (boundary_policy == DensityBoundaryPolicy::RenormalizeSource &&
            (source_index < stencil.support_radius_ticks ||
             source_index + stencil.support_radius_ticks >= grid::kWidth)) {
            ++candidate.source_diagnostics.boundary_corrected_sources;
        }
    }
    candidate.status = DensityEvaluationStatus::Valid;
    result.status = DensityEvaluationStatus::Valid;
    result.diagnostics = candidate.source_diagnostics;
    prepared = candidate;
    return result;
}

DensityEvaluationResult VectorizedDensityEngine::evaluatePreparedStencil(
    const ConservativeDensitySoA& prepared,
    const WendlandC2Stencil& stencil,
    DensityField& output) const noexcept {
    DensityEvaluationResult result{};
    if (!prepared.valid() || !stencil.valid() ||
        !(stencil.smoothing_length_ticks > 0.0F) ||
        !(stencil.tick_spacing > 0.0F)) {
        return result;
    }
    result.diagnostics = prepared.source_diagnostics;
    DensityField candidate{};
#if defined(KINETIC_ENABLE_AVX512) && defined(__AVX512F__)
    const __m512 h = _mm512_set1_ps(stencil.smoothing_length_ticks);
    const __m512 alpha = _mm512_set1_ps(
        (0.75F / stencil.smoothing_length_ticks) *
        stencil.normalization_scale);
    const __m512 two = _mm512_set1_ps(2.0F);
    const __m512 half = _mm512_set1_ps(0.5F);
    const __m512 one = _mm512_set1_ps(1.0F);
    const __m512 sign_mask = _mm512_set1_ps(-0.0F);
    for (std::size_t target = 0U; target < grid::kWidth; ++target) {
        const __m512 target_position =
            _mm512_set1_ps(prepared.positions[target]);
        __m512 accumulator = _mm512_setzero_ps();
        for (std::size_t source_index = 0U; source_index < grid::kWidth;
             source_index += 16U) {
            const __m512 distance = _mm512_andnot_ps(
                sign_mask,
                _mm512_sub_ps(
                    target_position,
                    _mm512_load_ps(&prepared.positions[source_index])));
            const __m512 q = _mm512_div_ps(distance, h);
            const __mmask16 support =
                _mm512_cmp_ps_mask(q, two, _CMP_LT_OQ);
            const __m512 base =
                _mm512_sub_ps(one, _mm512_mul_ps(half, q));
            const __m512 squared = _mm512_mul_ps(base, base);
            const __m512 fourth = _mm512_mul_ps(squared, squared);
            const __m512 kernel = _mm512_mul_ps(
                _mm512_mul_ps(alpha, fourth),
                _mm512_add_ps(_mm512_mul_ps(two, q), one));
            accumulator = _mm512_mask3_fmadd_ps(
                _mm512_load_ps(&prepared.effective_masses[source_index]),
                kernel, accumulator, support);
        }
        alignas(64) std::array<float, 16U> lanes{};
        _mm512_store_ps(lanes.data(), accumulator);
        float density = 0.0F;
        for (const float lane : lanes) {
            density += lane;
        }
        candidate.rho[target] = density;
    }
#else
    for (std::size_t target = 0U; target < grid::kWidth; ++target) {
        float density = 0.0F;
        const std::size_t left =
            target > stencil.support_radius_ticks
                ? target - stencil.support_radius_ticks
                : 0U;
        const std::size_t right = std::min(
            grid::kWidth - 1U,
            target + stencil.support_radius_ticks);
        for (std::size_t source_index = left; source_index <= right;
             ++source_index) {
            const std::size_t offset = target >= source_index
                                           ? target - source_index
                                           : source_index - target;
            density += prepared.effective_masses[source_index] *
                       stencil.weightAtOffset(offset);
        }
        candidate.rho[target] = density;
    }
#endif
    const double spacing = static_cast<double>(stencil.tick_spacing);
    for (std::size_t target = 0U; target < grid::kWidth; ++target) {
        const float density = candidate.rho[target];
        if (!std::isfinite(density) || density < 0.0F) {
            result.status = DensityEvaluationStatus::NonFiniteDensity;
            return result;
        }
        const double represented_density = static_cast<double>(density);
        result.diagnostics.integrated_density +=
            represented_density * spacing;
        result.diagnostics.density_first_moment +=
            represented_density * spacing *
            static_cast<double>(prepared.positions[target]);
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

void VectorizedDensityEngine::evaluatePrepared(const DensitySoA& prepared,
                                               const float h,
                                               DensityField& output) const noexcept {
#if defined(KINETIC_ENABLE_AVX512) && defined(__AVX512F__)
    const __m512 h_vec = _mm512_set1_ps(h);
    const __m512 alpha = _mm512_set1_ps(0.75F);
    const __m512 two = _mm512_set1_ps(2.0F);
    const __m512 half = _mm512_set1_ps(0.5F);
    const __m512 sign_mask = _mm512_set1_ps(-0.0F);
    for (std::size_t target = 0U; target < grid::kWidth; ++target) {
        const __m512 target_vec = _mm512_set1_ps(prepared.positions[target]);
        __m512 accumulator = _mm512_setzero_ps();
        for (std::size_t i = 0U; i < grid::kWidth; i += 16U) {
            const __m512 distance = _mm512_andnot_ps(
                sign_mask, _mm512_sub_ps(target_vec,
                                         _mm512_load_ps(&prepared.positions[i])));
            const __m512 q = _mm512_div_ps(distance, h_vec);
            const __mmask16 support = _mm512_cmp_ps_mask(q, two, _CMP_LT_OQ);
            const __m512 one_minus_half_q = _mm512_sub_ps(
                _mm512_set1_ps(1.0F), _mm512_mul_ps(half, q));
            const __m512 squared = _mm512_mul_ps(one_minus_half_q,
                                                 one_minus_half_q);
            const __m512 fourth = _mm512_mul_ps(squared, squared);
            const __m512 kernel = _mm512_mul_ps(
                _mm512_mul_ps(_mm512_div_ps(alpha, h_vec), fourth),
                _mm512_add_ps(_mm512_mul_ps(q, two), _mm512_set1_ps(1.0F)));
            accumulator = _mm512_mask3_fmadd_ps(
                _mm512_load_ps(&prepared.masses[i]), kernel, accumulator, support);
        }
        alignas(64) std::array<float, 16U> lanes{};
        _mm512_store_ps(lanes.data(), accumulator);
        float sum = 0.0F;
        for (const float value : lanes) {
            sum += value;
        }
        output.rho[target] = sum;
    }
#else
    output.rho.fill(0.0F);
    for (std::size_t target = 0U; target < grid::kWidth; ++target) {
        float density = 0.0F;
        for (std::size_t source_index = 0U; source_index < grid::kWidth;
             ++source_index) {
            const float distance = prepared.positions[target] -
                                   prepared.positions[source_index];
            density += prepared.masses[source_index] *
                       wendlandC2(distance, h);
        }
        output.rho[target] = density;
    }
#endif
}

}  // namespace kinetic::sph
