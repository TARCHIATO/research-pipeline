#include "kinetic/features/MultiHorizonPressure.h"

#include <algorithm>
#include <cmath>

namespace kinetic::features {

MultiHorizonPressurePlan MultiHorizonPressureModel::buildPlan(
    const MultiHorizonPressureConfig &config, const std::uint64_t generation,
    const std::uint64_t expected_ofi_generation) noexcept {
  MultiHorizonPressurePlan plan{};
  plan.config_ = config;
  plan.generation_ = generation;
  plan.expected_ofi_generation_ = expected_ofi_generation;

  if (generation == 0U) {
    plan.status_ = MultiHorizonPressurePlanStatus::InvalidGeneration;
    return plan;
  }
  if (expected_ofi_generation == 0U) {
    plan.status_ = MultiHorizonPressurePlanStatus::InvalidOfiGeneration;
    return plan;
  }
  if (config.horizon_count == 0U || config.horizon_count > kMaxOfiHorizons ||
      !std::isfinite(config.maximum_absolute_pressure) ||
      config.maximum_absolute_pressure <= 0.0) {
    return plan;
  }

  double weight_sum = 0.0;
  for (std::size_t index = 0U; index < config.horizon_count; ++index) {
    const double weight = config.weights[index];
    const double scale = config.scales_lots[index];
    if (!std::isfinite(weight) || weight < 0.0 || !std::isfinite(scale) ||
        scale <= 0.0) {
      return plan;
    }
    plan.reciprocal_scales_[index] = 1.0 / scale;
    weight_sum += weight;
  }
  if (!std::isfinite(weight_sum) || weight_sum <= 0.0) {
    return plan;
  }
  for (std::size_t index = 0U; index < config.horizon_count; ++index) {
    plan.normalized_weights_[index] = config.weights[index] / weight_sum;
  }
  plan.status_ = MultiHorizonPressurePlanStatus::Valid;
  return plan;
}

MultiHorizonPressureResult MultiHorizonPressureModel::evaluate(
    const FeatureSnapshot &features, const MultiHorizonPressurePlan &plan,
    const bool downstream_ready,
    const std::uint64_t qualified_ofi_generation) noexcept {
  MultiHorizonPressureResult result{};
  result.plan_generation = plan.generation();
  result.ofi_generation = features.ofi_plan_generation;
  result.horizon_count = plan.config().horizon_count;

  if (!plan.valid()) {
    return result;
  }
  if (!features.valid) {
    result.status = MultiHorizonPressureStatus::InvalidFeatures;
    return result;
  }
  if (!downstream_ready || qualified_ofi_generation == 0U) {
    result.status = MultiHorizonPressureStatus::DownstreamNotReady;
    return result;
  }
  if (features.ofi_plan_generation != plan.expectedOfiGeneration() ||
      qualified_ofi_generation != plan.expectedOfiGeneration()) {
    result.status = MultiHorizonPressureStatus::OfiGenerationMismatch;
    return result;
  }
  if (!features.ofi_stationary ||
      features.ofi_mode != OfiMode::StationaryMulti) {
    result.status = MultiHorizonPressureStatus::InvalidOfiMode;
    return result;
  }
  if (static_cast<std::size_t>(features.ofi_horizon_count) !=
      plan.config().horizon_count) {
    result.status = MultiHorizonPressureStatus::HorizonCountMismatch;
    return result;
  }

  double pressure = 0.0;
  for (std::size_t index = 0U; index < plan.config().horizon_count; ++index) {
    const double ofi = static_cast<double>(features.ofi_horizons[index]);
    const double scaled = ofi * plan.reciprocalScales()[index];
    const double normalized = scaled / (1.0 + std::abs(scaled));
    const double contribution = plan.normalizedWeights()[index] * normalized;
    if (!std::isfinite(normalized) || !std::isfinite(contribution)) {
      result.status = MultiHorizonPressureStatus::NonFiniteOutput;
      return result;
    }
    result.normalized_ofi[index] = normalized;
    result.weighted_contributions[index] = contribution;
    pressure += contribution;
  }
  if (!std::isfinite(pressure)) {
    result.status = MultiHorizonPressureStatus::NonFiniteOutput;
    return result;
  }

  result.raw_pressure = pressure;
  result.pressure =
      std::clamp(pressure, -plan.config().maximum_absolute_pressure,
                 plan.config().maximum_absolute_pressure);
  result.clipped = result.pressure != result.raw_pressure;
  result.status = MultiHorizonPressureStatus::Applied;
  return result;
}

} // namespace kinetic::features
