#pragma once

#include "kinetic/features/FeatureEngine.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace kinetic::features {

struct MultiHorizonPressureConfig final {
  std::array<double, kMaxOfiHorizons> weights{1.0, 0.5, 0.25, 0.0};
  std::array<double, kMaxOfiHorizons> scales_lots{100.0, 500.0, 2'000.0, 1.0};
  std::size_t horizon_count{3U};
  double maximum_absolute_pressure{1.0};
};

enum class MultiHorizonPressurePlanStatus : std::uint8_t {
  Valid = 0,
  InvalidConfiguration = 1,
  InvalidGeneration = 2,
  InvalidOfiGeneration = 3,
};

class MultiHorizonPressurePlan final {
public:
  [[nodiscard]] bool valid() const noexcept {
    return status_ == MultiHorizonPressurePlanStatus::Valid;
  }
  [[nodiscard]] const MultiHorizonPressureConfig &config() const noexcept {
    return config_;
  }
  [[nodiscard]] const std::array<double, kMaxOfiHorizons> &
  reciprocalScales() const noexcept {
    return reciprocal_scales_;
  }
  [[nodiscard]] const std::array<double, kMaxOfiHorizons> &
  normalizedWeights() const noexcept {
    return normalized_weights_;
  }
  [[nodiscard]] std::uint64_t generation() const noexcept {
    return generation_;
  }
  [[nodiscard]] std::uint64_t expectedOfiGeneration() const noexcept {
    return expected_ofi_generation_;
  }
  [[nodiscard]] MultiHorizonPressurePlanStatus status() const noexcept {
    return status_;
  }

private:
  friend class MultiHorizonPressureModel;

  MultiHorizonPressureConfig config_{};
  std::array<double, kMaxOfiHorizons> reciprocal_scales_{};
  std::array<double, kMaxOfiHorizons> normalized_weights_{};
  std::uint64_t generation_{};
  std::uint64_t expected_ofi_generation_{};
  MultiHorizonPressurePlanStatus status_{
      MultiHorizonPressurePlanStatus::InvalidConfiguration};
};

enum class MultiHorizonPressureStatus : std::uint8_t {
  Applied = 0,
  InvalidPlan = 1,
  InvalidFeatures = 2,
  DownstreamNotReady = 3,
  OfiGenerationMismatch = 4,
  InvalidOfiMode = 5,
  HorizonCountMismatch = 6,
  NonFiniteOutput = 7,
};

struct MultiHorizonPressureResult final {
  MultiHorizonPressureStatus status{MultiHorizonPressureStatus::InvalidPlan};
  std::array<double, kMaxOfiHorizons> normalized_ofi{};
  std::array<double, kMaxOfiHorizons> weighted_contributions{};
  double raw_pressure{};
  double pressure{};
  std::uint64_t plan_generation{};
  std::uint64_t ofi_generation{};
  std::size_t horizon_count{};
  bool clipped{false};

  [[nodiscard]] bool applied() const noexcept {
    return status == MultiHorizonPressureStatus::Applied;
  }
};

class MultiHorizonPressureModel final {
public:
  [[nodiscard]] static MultiHorizonPressurePlan
  buildPlan(const MultiHorizonPressureConfig &config, std::uint64_t generation,
            std::uint64_t expected_ofi_generation) noexcept;

  [[nodiscard]] static MultiHorizonPressureResult
  evaluate(const FeatureSnapshot &features,
           const MultiHorizonPressurePlan &plan, bool downstream_ready,
           std::uint64_t qualified_ofi_generation) noexcept;
};

} // namespace kinetic::features
