#pragma once

#include "kinetic/grid/CircularGrid.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace kinetic::sph {

enum class KernelStencilStatus : std::uint8_t {
    Valid = 0,
    InvalidSmoothingLength = 1,
    InvalidSpacing = 2,
    SupportExceedsGrid = 3,
    DegenerateNormalization = 4,
};

struct WendlandC2Config final {
    float smoothing_length_ticks{4.0F};
    float tick_spacing{1.0F};
    bool normalize_discrete{true};
};

struct alignas(64) WendlandC2Stencil final {
    std::array<float, grid::kWidth> weights_by_offset{};
    KernelStencilStatus status{KernelStencilStatus::InvalidSmoothingLength};
    std::size_t support_radius_ticks{};
    float smoothing_length_ticks{};
    float tick_spacing{};
    float raw_discrete_integral{};
    float normalization_scale{};
    float normalized_discrete_integral{};

    [[nodiscard]] bool valid() const noexcept {
        return status == KernelStencilStatus::Valid;
    }

    [[nodiscard]] float weightAtOffset(
        const std::size_t offset_ticks) const noexcept {
        return offset_ticks < weights_by_offset.size()
                   ? weights_by_offset[offset_ticks]
                   : 0.0F;
    }
};

// One-dimensional Wendland C2 kernel with q = |x| / h and compact support
// q < 2. The factor 3 / (4h) gives unit continuous integral on R.
[[nodiscard]] float wendlandC2(float distance_ticks, float h) noexcept;

[[nodiscard]] WendlandC2Stencil buildWendlandC2Stencil(
    const WendlandC2Config& config) noexcept;

}  // namespace kinetic::sph
