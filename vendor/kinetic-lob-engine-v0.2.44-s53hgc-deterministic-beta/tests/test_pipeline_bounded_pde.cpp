#include "kinetic/pipeline/KineticPipeline.h"

#include <cassert>

namespace {

kinetic::contract::CanonicalRecord bid(const std::uint64_t sequence,
                                       const std::uint64_t id,
                                       const std::uint64_t size) {
  kinetic::contract::CanonicalRecord record{};
  record.kinetic_sequence = sequence;
  record.feed_sequence = sequence;
  record.instrument_id = 42U;
  record.event_type = kinetic::contract::EventType::Add;
  record.side = kinetic::contract::Side::Bid;
  record.order_id = id;
  record.price_ticks = 0;
  record.size_lots = size;
  return record;
}

} // namespace

int main() {
  kinetic::pde::PdeParameters parameters{};
  parameters.dx = 1.0F;
  parameters.cfl_limit = 0.5F;
  kinetic::pipeline::KineticPipeline<16U> empty(parameters);
  auto result = empty.advancePdeBoundedWithActivePlan(0.1);
  assert(result.status == kinetic::pde::BoundedPdeStepStatus::NoActivePlan);

  kinetic::pipeline::KineticPipeline<16U> pipeline(parameters);
  assert(pipeline.processEvent(8U, bid(1U, 10U, 20U)).status ==
         kinetic::pipeline::ProcessStatus::Applied);
  pipeline.evaluateDensity(4.0F);

  kinetic::pde::PdeForcingConfig forcing_config{};
  forcing_config.dx_ticks = 1.0F;
  forcing_config.density_scale_lots_per_tick = 2.0F;
  forcing_config.ofi_scale_lots = 10.0F;
  forcing_config.imbalance_weight = 1.0F;
  forcing_config.drift_gain_ticks_per_second = 4.0F;
  forcing_config.max_abs_velocity_ticks_per_second = 4.0F;
  kinetic::pde::PdeAcceptanceBudget budget{};
  budget.max_cfl_number = 0.4;
  kinetic::pde::PdeSubstepConfig substeps{};
  substeps.max_substeps = 4U;
  substeps.cfl_safety_factor = 1.0;

  auto plan =
      decltype(pipeline)::buildPdeForcingExecutionPlan(forcing_config, 21U);
  auto activation =
      pipeline.activatePdeForcingExecutionPlan(plan, budget, substeps);
  assert(activation.activated());
  const auto before = pipeline.pdeState().rho;
  result = pipeline.advancePdeBoundedWithActivePlan(0.3);
  assert(result.applied());
  assert(result.required_substeps == 3U);
  assert(result.completed_substeps == 3U);
  assert(pipeline.pdeState().rho != before);
  const auto committed_state = pipeline.pdeState().rho;
  const auto committed_forcing = pipeline.pdeForcing().velocity;

  substeps.max_substeps = 2U;
  plan = decltype(pipeline)::buildPdeForcingExecutionPlan(forcing_config, 22U);
  assert(pipeline.activatePdeForcingExecutionPlan(plan, budget, substeps)
             .activated());
  result = pipeline.advancePdeBoundedWithActivePlan(0.3);
  assert(result.status ==
         kinetic::pde::BoundedPdeStepStatus::SubstepLimitExceeded);
  assert(pipeline.pdeState().rho == committed_state);
  assert(pipeline.pdeForcing().velocity == committed_forcing);

  substeps.max_substeps = 0U;
  plan = decltype(pipeline)::buildPdeForcingExecutionPlan(forcing_config, 23U);
  activation = pipeline.activatePdeForcingExecutionPlan(plan, budget, substeps);
  assert(
      activation.status ==
      kinetic::pipeline::PdePlanActivationStatus::InvalidSubstepConfiguration);
  assert(pipeline.activePdeForcingPlanGeneration() == 22U);

  assert(pipeline.processEvent(8U, bid(3U, 11U, 1U)).status ==
         kinetic::pipeline::ProcessStatus::Gap);
  result = pipeline.advancePdeBoundedWithActivePlan(0.01);
  assert(result.status == kinetic::pde::BoundedPdeStepStatus::ResyncRequired);

  const auto &counters = pipeline.pdeTelemetry().counters;
  assert(counters.plan_activation_attempts == 3U);
  assert(counters.plan_activations == 2U);
  assert(counters.invalid_substep_config_activations == 1U);
  assert(counters.bounded_advance_attempts == 3U);
  assert(counters.bounded_advances_applied == 1U);
  assert(counters.bounded_advance_rejections == 2U);
  assert(counters.bounded_substeps_completed == 3U);
  assert(counters.bounded_substep_limit_rejections == 1U);
  assert(counters.bounded_resync_rejections == 1U);
  assert(pipeline.pdeTelemetry().last_bounded_result_sequence == 3U);
  return 0;
}
