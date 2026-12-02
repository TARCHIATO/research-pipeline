#include "kinetic/sph/DensityParityGate.h"
#include "kinetic/sph/VectorizedDensityEngine.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>

namespace {

using Clock = std::chrono::steady_clock;
constexpr std::size_t kWarmup = 20U;
constexpr std::size_t kSamples = 200U;

template <typename Function>
std::uint64_t measureNanoseconds(Function&& function) {
    const auto started = Clock::now();
    function();
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() -
                                                             started)
            .count());
}

}  // namespace

int main() {
    using namespace kinetic;
    grid::CircularGrid source{};
    for (std::size_t logical = 0U; logical < grid::kWidth; ++logical) {
        if (logical % 3U == 0U || logical == grid::kWidth - 1U) {
            (void)source.addMass(
                source.priceAtLogical(logical),
                static_cast<float>((logical * 13U) % 211U + 1U));
        }
    }
    constexpr float kSmoothingLength = 5.5F;
    const sph::WendlandC2Stencil stencil =
        sph::buildWendlandC2Stencil({kSmoothingLength, 1.0F, true});
    if (!stencil.valid()) {
        return 1;
    }

    sph::DensityEngine scalar{};
    sph::VectorizedDensityEngine vectorized{};
    sph::ConservativeDensitySoA prepared{};
    if (!vectorized
             .prepareStencil(source, stencil,
                             sph::DensityBoundaryPolicy::RenormalizeSource,
                             prepared)
             .valid()) {
        return 1;
    }
    sph::DensityField legacy_output{};
    sph::DensityField scalar_output{};
    sph::DensityField prepared_output{};
    sph::DensityEvaluationResult scalar_result{};
    sph::DensityEvaluationResult prepared_result{};
    for (std::size_t warmup = 0U; warmup < kWarmup; ++warmup) {
        scalar.evaluate(source, kSmoothingLength, legacy_output);
        scalar_result = scalar.evaluateStencil(
            source, stencil, sph::DensityBoundaryPolicy::RenormalizeSource,
            scalar_output);
        prepared_result = vectorized.evaluatePreparedStencil(
            prepared, stencil, prepared_output);
    }

    std::array<std::uint64_t, kSamples> legacy_ns{};
    std::array<std::uint64_t, kSamples> conservative_ns{};
    std::array<std::uint64_t, kSamples> prepared_ns{};
    float sink = 0.0F;
    for (std::size_t sample = 0U; sample < kSamples; ++sample) {
        legacy_ns[sample] = measureNanoseconds([&] {
            scalar.evaluate(source, kSmoothingLength, legacy_output);
            sink += legacy_output.rho[128U];
        });
        conservative_ns[sample] = measureNanoseconds([&] {
            scalar_result = scalar.evaluateStencil(
                source, stencil,
                sph::DensityBoundaryPolicy::RenormalizeSource,
                scalar_output);
            sink += scalar_output.rho[128U];
        });
        prepared_ns[sample] = measureNanoseconds([&] {
            prepared_result = vectorized.evaluatePreparedStencil(
                prepared, stencil, prepared_output);
            sink += prepared_output.rho[128U];
        });
    }
    std::sort(legacy_ns.begin(), legacy_ns.end());
    std::sort(conservative_ns.begin(), conservative_ns.end());
    std::sort(prepared_ns.begin(), prepared_ns.end());
    const sph::DensityParityResult parity = sph::evaluateDensityParity(
        scalar_output, scalar_result, prepared_output, prepared_result,
        sph::DensityParityBudget{2.0e-5, 2.0e-5, 1.0e-12, 1.0e-3, 1.0e-2});
    std::cout << "density_gate=" << (parity.accepted ? "pass" : "fail")
              << " backend="
              << (sph::VectorizedDensityEngine::backend() ==
                          sph::DensityBackend::Avx512
                      ? "avx512"
                      : "scalar-fallback")
              << " legacy_p50_ns=" << legacy_ns[kSamples / 2U]
              << " conservative_p50_ns=" << conservative_ns[kSamples / 2U]
              << " prepared_p50_ns=" << prepared_ns[kSamples / 2U]
              << " legacy_p99_ns=" << legacy_ns[198U]
              << " conservative_p99_ns=" << conservative_ns[198U]
              << " prepared_p99_ns=" << prepared_ns[198U]
              << " max_abs_error=" << parity.maximum_absolute_error
              << " mass_error=" << parity.integrated_density_error
              << " sink=" << sink << '\n';
    return parity.accepted && scalar_result.valid() && prepared_result.valid()
               ? 0
               : 1;
}
