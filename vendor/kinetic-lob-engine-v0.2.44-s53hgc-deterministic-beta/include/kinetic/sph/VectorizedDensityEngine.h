#pragma once

#include "kinetic/sph/DensityEngine.h"

#include <array>
#include <cstdint>

namespace kinetic::sph {

struct alignas(64) DensitySoA final {
    std::array<float, grid::kWidth> masses{};
    std::array<float, grid::kWidth> positions{};
};

struct alignas(64) ConservativeDensitySoA final {
    std::array<float, grid::kWidth> effective_masses{};
    std::array<float, grid::kWidth> positions{};
    DensityDiagnostics source_diagnostics{};
    DensityEvaluationStatus status{DensityEvaluationStatus::InvalidStencil};

    [[nodiscard]] bool valid() const noexcept {
        return status == DensityEvaluationStatus::Valid;
    }
};

struct DensityPreparationResult final {
    DensityEvaluationStatus status{DensityEvaluationStatus::InvalidStencil};
    DensityDiagnostics diagnostics{};

    [[nodiscard]] bool valid() const noexcept {
        return status == DensityEvaluationStatus::Valid;
    }
};

enum class DensityBackend : std::uint8_t {
    ScalarFallback = 0,
    Avx512 = 1,
};

/** Structure-of-arrays density evaluation with explicitly selected and qualified backends. */
class VectorizedDensityEngine final {
public:
    [[nodiscard]] static DensityBackend backend() noexcept;

    void prepare(const grid::CircularGrid& source, DensitySoA& prepared) const noexcept;

    void evaluatePrepared(const DensitySoA& prepared, float h,
                          DensityField& output) const noexcept;

    void evaluate(const grid::CircularGrid& source, float h,
                  DensityField& output) const noexcept;

    [[nodiscard]] DensityPreparationResult prepareStencil(
        const grid::CircularGrid& source,
        const WendlandC2Stencil& stencil,
        DensityBoundaryPolicy boundary_policy,
        ConservativeDensitySoA& prepared) const noexcept;

    [[nodiscard]] DensityEvaluationResult evaluatePreparedStencil(
        const ConservativeDensitySoA& prepared,
        const WendlandC2Stencil& stencil,
        DensityField& output) const noexcept;
};

}  // namespace kinetic::sph
