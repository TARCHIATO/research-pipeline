#include "kinetic/sph/WendlandC2Kernel.h"

#include <cassert>
#include <cmath>
#include <limits>

int main() {
    using namespace kinetic::sph;
    assert(std::fabs(wendlandC2(0.0F, 4.0F) - 0.1875F) < 1.0e-7F);
    assert(wendlandC2(1.5F, 4.0F) == wendlandC2(-1.5F, 4.0F));
    assert(wendlandC2(7.999F, 4.0F) > 0.0F);
    assert(wendlandC2(8.0F, 4.0F) == 0.0F);
    assert(wendlandC2(0.0F, 0.0F) == 0.0F);
    assert(wendlandC2(std::numeric_limits<float>::infinity(), 4.0F) == 0.0F);

    const WendlandC2Stencil normalized =
        buildWendlandC2Stencil({4.0F, 1.0F, true});
    assert(normalized.valid());
    assert(normalized.support_radius_ticks == 8U);
    assert(normalized.weightAtOffset(0U) > normalized.weightAtOffset(1U));
    assert(normalized.weightAtOffset(8U) == 0.0F);
    assert(normalized.weightAtOffset(256U) == 0.0F);
    assert(std::fabs(normalized.normalized_discrete_integral - 1.0F) <
           1.0e-6F);

    const WendlandC2Stencil raw =
        buildWendlandC2Stencil({4.0F, 1.0F, false});
    assert(raw.valid());
    assert(raw.normalization_scale == 1.0F);
    assert(std::fabs(raw.raw_discrete_integral -
                     raw.normalized_discrete_integral) < 1.0e-7F);

    assert(buildWendlandC2Stencil({0.0F, 1.0F, true}).status ==
           KernelStencilStatus::InvalidSmoothingLength);
    assert(buildWendlandC2Stencil({4.0F, 0.0F, true}).status ==
           KernelStencilStatus::InvalidSpacing);
    assert(buildWendlandC2Stencil({128.0F, 1.0F, true}).status ==
           KernelStencilStatus::SupportExceedsGrid);
    return 0;
}
