#include "kinetic/pde/PdeForcingModel.h"

#include <cassert>
#include <cmath>
#include <limits>

int main() {
  kinetic::pde::PdeForcingModel model{};
  kinetic::pde::PdeState density{};
  density.rho.fill(2.0F);
  density.rho[128U] = 6.0F;
  kinetic::features::FeatureSnapshot features{};
  features.bid_depth = 60.0F;
  features.ask_depth = 40.0F;
  features.imbalance = 0.2F;
  features.ofi = 20.0F;
  features.valid = true;

  kinetic::pde::PdeForcingConfig config{};
  config.dx_ticks = 0.5F;
  config.density_scale_lots_per_tick = 2.0F;
  config.ofi_scale_lots = 10.0F;
  config.imbalance_weight = 0.5F;
  config.ofi_weight = 0.5F;
  config.drift_gain_ticks_per_second = 10.0F;
  config.gradient_gain_ticks_per_second = 4.0F;
  config.max_abs_velocity_ticks_per_second = 3.0F;
  config.relaxation_rate_per_second = 2.0F;
  config.target_density_lots_per_tick = 3.0F;
  config.pressure_mass_rate_lots_per_second = 128.0F;
  config.max_abs_source_rate_lots_per_tick_per_second = 2.25F;

  kinetic::pde::PdeForcing forcing{};
  forcing.velocity.fill(-99.0F);
  forcing.source_rate.fill(-99.0F);
  const auto result = model.build(density, features, config, forcing);
  assert(result.applied());
  assert(result.pressure_signal > 0.43F && result.pressure_signal < 0.44F);
  assert(result.max_abs_velocity == 3.0F);
  assert(result.max_abs_source_rate == 2.25F);
  assert(result.velocity_limited_cells > 0U);
  assert(result.source_limited_cells > 0U);
  assert(std::isfinite(result.integrated_source_rate));
  for (std::size_t index = 0U; index < kinetic::pde::kWidth; ++index) {
    assert(std::isfinite(forcing.velocity[index]));
    assert(std::fabs(forcing.velocity[index]) <= 3.0F);
    assert(std::isfinite(forcing.source_rate[index]));
    assert(std::fabs(forcing.source_rate[index]) <= 2.25F);
  }
  assert(forcing.velocity[127U] < forcing.velocity[129U]);

  const auto plan =
      kinetic::pde::PdeForcingModel::buildExecutionPlan(config, 17U);
  assert(plan.valid());
  assert(plan.generation() == 17U);
  assert(plan.config().dx_ticks == config.dx_ticks);
  kinetic::pde::PdeForcing planned_forcing{};
  const auto planned_result =
      model.build(density, features, plan, planned_forcing);
  assert(planned_result.applied());
  assert(planned_result.pressure_signal == result.pressure_signal);
  assert(planned_result.integrated_source_rate ==
         result.integrated_source_rate);
  assert(planned_forcing.velocity == forcing.velocity);
  assert(planned_forcing.source_rate == forcing.source_rate);

  const auto zero_generation =
      kinetic::pde::PdeForcingModel::buildExecutionPlan(config, 0U);
  assert(!zero_generation.valid());
  assert(zero_generation.status() ==
         kinetic::pde::PdeForcingPlanStatus::InvalidGeneration);
  planned_forcing.velocity.fill(91.0F);
  const auto invalid_plan_result =
      model.build(density, features, zero_generation, planned_forcing);
  assert(invalid_plan_result.status ==
         kinetic::pde::PdeForcingStatus::InvalidConfiguration);
  assert(planned_forcing.velocity.front() == 91.0F);

  const auto committed = forcing;
  config.dx_ticks = 0.0F;
  auto rejected = model.build(density, features, config, forcing);
  assert(rejected.status ==
         kinetic::pde::PdeForcingStatus::InvalidConfiguration);
  assert(forcing.velocity == committed.velocity);
  assert(forcing.source_rate == committed.source_rate);

  config.dx_ticks = 0.5F;
  density.rho[12U] = std::numeric_limits<float>::quiet_NaN();
  rejected = model.build(density, features, config, forcing);
  assert(rejected.status == kinetic::pde::PdeForcingStatus::InvalidDensity);
  assert(forcing.velocity == committed.velocity);

  density.rho[12U] = 2.0F;
  features.valid = false;
  rejected = model.build(density, features, config, forcing);
  assert(rejected.status == kinetic::pde::PdeForcingStatus::InvalidFeatures);
  assert(forcing.velocity == committed.velocity);
  return 0;
}
