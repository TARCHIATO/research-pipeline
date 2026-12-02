#include "kinetic/pde/PdeForcingModel.h"

#include <algorithm>
#include <cmath>

namespace kinetic::pde {
namespace {

[[nodiscard]] bool finiteNonNegative(const float value) noexcept {
  return std::isfinite(value) && value >= 0.0F;
}

[[nodiscard]] float bounded(const float value, const float magnitude,
                            std::uint32_t &limited_cells) noexcept {
  const float result = std::clamp(value, -magnitude, magnitude);
  if (result != value) {
    ++limited_cells;
  }
  return result;
}

} // namespace

bool PdeForcingModel::validConfig(const PdeForcingConfig &config) noexcept {
  return config.dx_ticks > 0.0F && std::isfinite(config.dx_ticks) &&
         config.density_scale_lots_per_tick > 0.0F &&
         std::isfinite(config.density_scale_lots_per_tick) &&
         config.ofi_scale_lots > 0.0F && std::isfinite(config.ofi_scale_lots) &&
         finiteNonNegative(config.imbalance_weight) &&
         finiteNonNegative(config.ofi_weight) &&
         finiteNonNegative(config.drift_gain_ticks_per_second) &&
         finiteNonNegative(config.gradient_gain_ticks_per_second) &&
         config.max_abs_velocity_ticks_per_second > 0.0F &&
         std::isfinite(config.max_abs_velocity_ticks_per_second) &&
         finiteNonNegative(config.relaxation_rate_per_second) &&
         finiteNonNegative(config.target_density_lots_per_tick) &&
         finiteNonNegative(config.pressure_mass_rate_lots_per_second) &&
         config.max_abs_source_rate_lots_per_tick_per_second > 0.0F &&
         std::isfinite(config.max_abs_source_rate_lots_per_tick_per_second);
}

PdeForcingExecutionPlan
PdeForcingModel::buildExecutionPlan(const PdeForcingConfig &config,
                                    const std::uint64_t generation) noexcept {
  PdeForcingExecutionPlan plan{};
  plan.config_ = config;
  plan.generation_ = generation;
  if (!validConfig(config)) {
    return plan;
  }
  if (generation == 0U) {
    plan.status_ = PdeForcingPlanStatus::InvalidGeneration;
    return plan;
  }
  plan.inverse_density_scale_ = 1.0F / config.density_scale_lots_per_tick;
  plan.inverse_ofi_scale_ = 1.0F / config.ofi_scale_lots;
  plan.pressure_source_scale_ = config.pressure_mass_rate_lots_per_second /
                                (static_cast<float>(kWidth) * config.dx_ticks);
  plan.status_ = PdeForcingPlanStatus::Valid;
  return plan;
}

float PdeForcingModel::softSign(const float value) noexcept {
  return value / (1.0F + std::fabs(value));
}

PdeForcingResult PdeForcingModel::build(
    const PdeState &density, const features::FeatureSnapshot &features,
    const PdeForcingConfig &config, PdeForcing &output) const noexcept {
  if (!validConfig(config)) {
    return {};
  }

  const float inverse_density_scale = 1.0F / config.density_scale_lots_per_tick;
  const float inverse_ofi_scale = 1.0F / config.ofi_scale_lots;
  const float pressure_source_scale =
      config.pressure_mass_rate_lots_per_second /
      (static_cast<float>(kWidth) * config.dx_ticks);
  return buildValidated(density, features, config, inverse_density_scale,
                        inverse_ofi_scale, pressure_source_scale, output);
}

PdeForcingResult PdeForcingModel::build(
    const PdeState &density, const features::FeatureSnapshot &features,
    const PdeForcingExecutionPlan &plan, PdeForcing &output) const noexcept {
  if (!plan.valid()) {
    return {};
  }
  return buildValidated(density, features, plan.config_,
                        plan.inverse_density_scale_, plan.inverse_ofi_scale_,
                        plan.pressure_source_scale_, output);
}

PdeForcingResult PdeForcingModel::buildValidated(
    const PdeState &density, const features::FeatureSnapshot &features,
    const PdeForcingConfig &config, const float inverse_density_scale,
    const float inverse_ofi_scale, const float pressure_source_scale,
    PdeForcing &output) const noexcept {
  PdeForcingResult result{};

  for (const float value : density.rho) {
    if (!finiteNonNegative(value)) {
      result.status = PdeForcingStatus::InvalidDensity;
      return result;
    }
  }
  if (!features.valid || !finiteNonNegative(features.bid_depth) ||
      !finiteNonNegative(features.ask_depth) ||
      !std::isfinite(features.imbalance) || features.imbalance < -1.0F ||
      features.imbalance > 1.0F || !std::isfinite(features.ofi)) {
    result.status = PdeForcingStatus::InvalidFeatures;
    return result;
  }

  const float normalized_ofi = softSign(features.ofi * inverse_ofi_scale);
  result.pressure_signal =
      std::clamp(config.imbalance_weight * features.imbalance +
                     config.ofi_weight * normalized_ofi,
                 -1.0F, 1.0F);

  const float pressure_source = result.pressure_signal * pressure_source_scale;
  PdeForcing candidate{};
  for (std::size_t index = 0U; index < kWidth; ++index) {
    const std::size_t left = index == 0U ? 0U : index - 1U;
    const std::size_t right = index + 1U == kWidth ? kWidth - 1U : index + 1U;
    const float normalized_gradient =
        0.5F * (density.rho[right] - density.rho[left]) * inverse_density_scale;
    const float raw_velocity =
        config.drift_gain_ticks_per_second * result.pressure_signal -
        config.gradient_gain_ticks_per_second * softSign(normalized_gradient);
    candidate.velocity[index] =
        bounded(raw_velocity, config.max_abs_velocity_ticks_per_second,
                result.velocity_limited_cells);

    const float relaxation =
        config.relaxation_rate_per_second *
        (config.target_density_lots_per_tick - density.rho[index]);
    const float raw_source = relaxation + pressure_source;
    candidate.source_rate[index] =
        bounded(raw_source, config.max_abs_source_rate_lots_per_tick_per_second,
                result.source_limited_cells);
    result.max_abs_velocity =
        std::max(result.max_abs_velocity, std::fabs(candidate.velocity[index]));
    result.max_abs_source_rate = std::max(
        result.max_abs_source_rate, std::fabs(candidate.source_rate[index]));
    result.integrated_source_rate +=
        static_cast<double>(candidate.source_rate[index]) *
        static_cast<double>(config.dx_ticks);
  }

  output = candidate;
  result.status = PdeForcingStatus::Applied;
  return result;
}

} // namespace kinetic::pde
