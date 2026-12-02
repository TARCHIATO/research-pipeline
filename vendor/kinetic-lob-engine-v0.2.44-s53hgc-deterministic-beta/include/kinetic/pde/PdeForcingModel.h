#pragma once

#include "kinetic/features/FeatureEngine.h"
#include "kinetic/pde/OperatorSplitSolver.h"

#include <cstdint>

namespace kinetic::pde {

// Unit contract:
// - density: lots / tick
// - velocity: ticks / second
// - source rate: lots / (tick * second)
// - dx: ticks
struct PdeForcingConfig final {
  float dx_ticks{1.0F};
  float density_scale_lots_per_tick{1.0F};
  float ofi_scale_lots{1.0F};
  float imbalance_weight{1.0F};
  float ofi_weight{0.0F};
  float drift_gain_ticks_per_second{0.0F};
  float gradient_gain_ticks_per_second{0.0F};
  float max_abs_velocity_ticks_per_second{1.0F};
  float relaxation_rate_per_second{0.0F};
  float target_density_lots_per_tick{0.0F};
  float pressure_mass_rate_lots_per_second{0.0F};
  float max_abs_source_rate_lots_per_tick_per_second{1.0F};
};

enum class PdeForcingStatus : std::uint8_t {
  Applied = 0,
  InvalidConfiguration = 1,
  InvalidDensity = 2,
  InvalidFeatures = 3,
};

enum class PdeForcingPlanStatus : std::uint8_t {
  Valid = 0,
  InvalidConfiguration = 1,
  InvalidGeneration = 2,
};

class PdeForcingExecutionPlan final {
public:
  [[nodiscard]] bool valid() const noexcept {
    return status_ == PdeForcingPlanStatus::Valid;
  }
  [[nodiscard]] const PdeForcingConfig &config() const noexcept {
    return config_;
  }
  [[nodiscard]] std::uint64_t generation() const noexcept {
    return generation_;
  }
  [[nodiscard]] PdeForcingPlanStatus status() const noexcept { return status_; }

private:
  friend class PdeForcingModel;

  PdeForcingConfig config_{};
  float inverse_density_scale_{};
  float inverse_ofi_scale_{};
  float pressure_source_scale_{};
  std::uint64_t generation_{};
  PdeForcingPlanStatus status_{PdeForcingPlanStatus::InvalidConfiguration};
};

struct PdeForcingResult final {
  PdeForcingStatus status{PdeForcingStatus::InvalidConfiguration};
  float pressure_signal{};
  float max_abs_velocity{};
  float max_abs_source_rate{};
  double integrated_source_rate{};
  std::uint32_t velocity_limited_cells{};
  std::uint32_t source_limited_cells{};

  [[nodiscard]] bool applied() const noexcept {
    return status == PdeForcingStatus::Applied;
  }
};

class PdeForcingModel final {
public:
  [[nodiscard]] static bool
  validConfig(const PdeForcingConfig &config) noexcept;

  [[nodiscard]] static PdeForcingExecutionPlan
  buildExecutionPlan(const PdeForcingConfig &config,
                     std::uint64_t generation) noexcept;

  // The destination is committed only when the complete candidate is valid.
  [[nodiscard]] PdeForcingResult
  build(const PdeState &density, const features::FeatureSnapshot &features,
        const PdeForcingConfig &config, PdeForcing &output) const noexcept;

  [[nodiscard]] PdeForcingResult
  build(const PdeState &density, const features::FeatureSnapshot &features,
        const PdeForcingExecutionPlan &plan, PdeForcing &output) const noexcept;

private:
  [[nodiscard]] static float softSign(float value) noexcept;
  [[nodiscard]] PdeForcingResult
  buildValidated(const PdeState &density,
                 const features::FeatureSnapshot &features,
                 const PdeForcingConfig &config, float inverse_density_scale,
                 float inverse_ofi_scale, float pressure_source_scale,
                 PdeForcing &output) const noexcept;
};

} // namespace kinetic::pde
