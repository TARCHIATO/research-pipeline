#include "kinetic/features/MultiHorizonPressure.h"

#include <cassert>
#include <cmath>
#include <limits>

namespace {

constexpr double kTolerance = 1.0e-6;

kinetic::features::FeatureSnapshot features() noexcept {
  kinetic::features::FeatureSnapshot snapshot{};
  snapshot.ofi_horizons = {100.0F, -500.0F, 2'000.0F, 0.0F};
  snapshot.ofi_plan_generation = 7U;
  snapshot.ofi_horizon_count = 3U;
  snapshot.ofi_mode = kinetic::features::OfiMode::StationaryMulti;
  snapshot.ofi_stationary = true;
  snapshot.valid = true;
  return snapshot;
}

} // namespace

int main() {
  using kinetic::features::MultiHorizonPressureConfig;
  using kinetic::features::MultiHorizonPressureModel;
  using kinetic::features::MultiHorizonPressurePlanStatus;
  using kinetic::features::MultiHorizonPressureStatus;
  using kinetic::features::OfiMode;

  MultiHorizonPressureConfig config{};
  const auto plan = MultiHorizonPressureModel::buildPlan(config, 11U, 7U);
  assert(plan.valid());
  assert(plan.generation() == 11U);
  assert(plan.expectedOfiGeneration() == 7U);

  const auto applied =
      MultiHorizonPressureModel::evaluate(features(), plan, true, 7U);
  assert(applied.applied());
  assert(std::abs(applied.normalized_ofi[0] - 0.5) < kTolerance);
  assert(std::abs(applied.normalized_ofi[1] + 0.5) < kTolerance);
  assert(std::abs(applied.normalized_ofi[2] - 0.5) < kTolerance);
  assert(std::abs(applied.pressure - (0.375 / 1.75)) < kTolerance);
  assert(!applied.clipped);

  assert(MultiHorizonPressureModel::buildPlan(config, 0U, 7U).status() ==
         MultiHorizonPressurePlanStatus::InvalidGeneration);
  assert(MultiHorizonPressureModel::buildPlan(config, 11U, 0U).status() ==
         MultiHorizonPressurePlanStatus::InvalidOfiGeneration);

  auto invalid_config = config;
  invalid_config.horizon_count = 0U;
  assert(
      MultiHorizonPressureModel::buildPlan(invalid_config, 11U, 7U).status() ==
      MultiHorizonPressurePlanStatus::InvalidConfiguration);
  invalid_config = config;
  invalid_config.weights[1] = -1.0;
  assert(
      !MultiHorizonPressureModel::buildPlan(invalid_config, 11U, 7U).valid());
  invalid_config = config;
  invalid_config.scales_lots[0] = 0.0;
  assert(
      !MultiHorizonPressureModel::buildPlan(invalid_config, 11U, 7U).valid());
  invalid_config = config;
  invalid_config.maximum_absolute_pressure =
      std::numeric_limits<double>::infinity();
  assert(
      !MultiHorizonPressureModel::buildPlan(invalid_config, 11U, 7U).valid());

  auto snapshot = features();
  snapshot.valid = false;
  assert(MultiHorizonPressureModel::evaluate(snapshot, plan, true, 7U).status ==
         MultiHorizonPressureStatus::InvalidFeatures);
  assert(
      MultiHorizonPressureModel::evaluate(features(), plan, false, 7U).status ==
      MultiHorizonPressureStatus::DownstreamNotReady);
  assert(
      MultiHorizonPressureModel::evaluate(features(), plan, true, 0U).status ==
      MultiHorizonPressureStatus::DownstreamNotReady);
  assert(
      MultiHorizonPressureModel::evaluate(features(), plan, true, 8U).status ==
      MultiHorizonPressureStatus::OfiGenerationMismatch);

  snapshot = features();
  snapshot.ofi_plan_generation = 8U;
  assert(MultiHorizonPressureModel::evaluate(snapshot, plan, true, 7U).status ==
         MultiHorizonPressureStatus::OfiGenerationMismatch);
  snapshot = features();
  snapshot.ofi_mode = OfiMode::StationarySingle;
  assert(MultiHorizonPressureModel::evaluate(snapshot, plan, true, 7U).status ==
         MultiHorizonPressureStatus::InvalidOfiMode);
  snapshot = features();
  snapshot.ofi_horizon_count = 2U;
  assert(MultiHorizonPressureModel::evaluate(snapshot, plan, true, 7U).status ==
         MultiHorizonPressureStatus::HorizonCountMismatch);

  auto clipped_config = config;
  clipped_config.weights = {1.0, 0.0, 0.0, 0.0};
  clipped_config.maximum_absolute_pressure = 0.25;
  const auto clipped_plan =
      MultiHorizonPressureModel::buildPlan(clipped_config, 12U, 7U);
  const auto clipped =
      MultiHorizonPressureModel::evaluate(features(), clipped_plan, true, 7U);
  assert(clipped.applied());
  assert(clipped.clipped);
  assert(std::abs(clipped.raw_pressure - 0.5) < kTolerance);
  assert(std::abs(clipped.pressure - 0.25) < kTolerance);
  return 0;
}
