#include "kinetic/sph/WendlandC2Kernel.h"

#include <cmath>
#include <limits>

namespace kinetic::sph {

float wendlandC2(const float distance_ticks, const float h) noexcept {
    if (!(h > 0.0F) || !std::isfinite(h) ||
        !std::isfinite(distance_ticks)) {
        return 0.0F;
    }
    const float q = std::fabs(distance_ticks) / h;
    if (q >= 2.0F) {
        return 0.0F;
    }
    const float one_minus_half_q = 1.0F - 0.5F * q;
    const float squared = one_minus_half_q * one_minus_half_q;
    const float fourth = squared * squared;
    return (0.75F / h) * fourth * (2.0F * q + 1.0F);
}

WendlandC2Stencil buildWendlandC2Stencil(
    const WendlandC2Config& config) noexcept {
    WendlandC2Stencil stencil{};
    if (!(config.smoothing_length_ticks > 0.0F) ||
        !std::isfinite(config.smoothing_length_ticks)) {
        stencil.status = KernelStencilStatus::InvalidSmoothingLength;
        return stencil;
    }
    if (!(config.tick_spacing > 0.0F) ||
        !std::isfinite(config.tick_spacing)) {
        stencil.status = KernelStencilStatus::InvalidSpacing;
        return stencil;
    }
    const double support_in_ticks =
        2.0 * static_cast<double>(config.smoothing_length_ticks) /
        static_cast<double>(config.tick_spacing);
    if (!std::isfinite(support_in_ticks) ||
        support_in_ticks >= static_cast<double>(grid::kWidth)) {
        stencil.status = KernelStencilStatus::SupportExceedsGrid;
        return stencil;
    }
    stencil.support_radius_ticks =
        static_cast<std::size_t>(std::ceil(support_in_ticks));
    stencil.smoothing_length_ticks = config.smoothing_length_ticks;
    stencil.tick_spacing = config.tick_spacing;

    double symmetric_sum = 0.0;
    for (std::size_t offset = 0U;
         offset <= stencil.support_radius_ticks; ++offset) {
        const float distance =
            static_cast<float>(offset) * config.tick_spacing;
        const float weight =
            wendlandC2(distance, config.smoothing_length_ticks);
        stencil.weights_by_offset[offset] = weight;
        symmetric_sum += offset == 0U ? static_cast<double>(weight)
                                     : 2.0 * static_cast<double>(weight);
    }
    const double raw_integral =
        symmetric_sum * static_cast<double>(config.tick_spacing);
    if (!(raw_integral > 0.0) || !std::isfinite(raw_integral) ||
        raw_integral > static_cast<double>(std::numeric_limits<float>::max())) {
        stencil.status = KernelStencilStatus::DegenerateNormalization;
        return stencil;
    }
    stencil.raw_discrete_integral = static_cast<float>(raw_integral);
    stencil.normalization_scale =
        config.normalize_discrete ? static_cast<float>(1.0 / raw_integral)
                                  : 1.0F;
    double normalized_sum = 0.0;
    for (std::size_t offset = 0U;
         offset <= stencil.support_radius_ticks; ++offset) {
        stencil.weights_by_offset[offset] *= stencil.normalization_scale;
        const double weight =
            static_cast<double>(stencil.weights_by_offset[offset]);
        normalized_sum += offset == 0U ? weight : 2.0 * weight;
    }
    stencil.normalized_discrete_integral = static_cast<float>(
        normalized_sum * static_cast<double>(config.tick_spacing));
    stencil.status = KernelStencilStatus::Valid;
    return stencil;
}

}  // namespace kinetic::sph
