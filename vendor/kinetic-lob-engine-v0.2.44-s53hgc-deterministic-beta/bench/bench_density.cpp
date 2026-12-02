#include "kinetic/sph/VectorizedDensityEngine.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;
constexpr std::size_t kWarmup = 10U;
constexpr std::size_t kSamples = 100U;

template <typename Function>
std::uint64_t measureNanoseconds(Function&& function) {
    const auto begin = Clock::now();
    function();
    const auto end = Clock::now();
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(end - begin)
            .count());
}

}  // namespace

int main() {
    kinetic::grid::CircularGrid source{};
    for (std::int32_t price = -32; price <= 32; ++price) {
        (void)source.addMass(price, static_cast<float>(price + 33));
    }

    kinetic::sph::DensityEngine scalar{};
    kinetic::sph::VectorizedDensityEngine vectorized{};
    kinetic::sph::DensitySoA prepared{};
    kinetic::sph::DensityField output{};
    vectorized.prepare(source, prepared);
    for (std::size_t i = 0U; i < kWarmup; ++i) {
        scalar.evaluate(source, 4.0F, output);
        vectorized.evaluatePrepared(prepared, 4.0F, output);
    }

    std::vector<std::uint64_t> scalar_ns;
    std::vector<std::uint64_t> vector_ns;
    scalar_ns.reserve(kSamples);
    vector_ns.reserve(kSamples);
    volatile float sink = 0.0F;
    for (std::size_t sample = 0U; sample < kSamples; ++sample) {
        scalar_ns.push_back(measureNanoseconds([&] {
            scalar.evaluate(source, 4.0F, output);
            sink = output.rho[128U];
        }));
        vector_ns.push_back(measureNanoseconds([&] {
            vectorized.evaluatePrepared(prepared, 4.0F, output);
            sink = output.rho[128U];
        }));
    }
    std::sort(scalar_ns.begin(), scalar_ns.end());
    std::sort(vector_ns.begin(), vector_ns.end());
    std::cout << "backend="
              << (kinetic::sph::VectorizedDensityEngine::backend() ==
                          kinetic::sph::DensityBackend::Avx512
                      ? "avx512"
                      : "scalar-fallback")
              << " scalar_p50_ns=" << scalar_ns[kSamples / 2U]
              << " vector_p50_ns=" << vector_ns[kSamples / 2U]
              << " scalar_p99_ns=" << scalar_ns[99U]
              << " vector_p99_ns=" << vector_ns[99U]
              << " sink=" << sink << '\n';
    return 0;
}
