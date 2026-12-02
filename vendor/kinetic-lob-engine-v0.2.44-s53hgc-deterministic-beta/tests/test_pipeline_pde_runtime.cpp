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
  parameters.viscosity = 0.0F;
  parameters.cfl_limit = 0.5F;
  kinetic::pipeline::KineticPipeline<16U> pipeline(parameters);

  auto advance = pipeline.advancePdeWithActivePlan(0.01);
  assert(advance.status == kinetic::pipeline::PipelinePdeStatus::NoActivePlan);
  assert(pipeline.pdeTelemetry().counters.no_active_plan == 1U);

  assert(pipeline.processEvent(7U, bid(1U, 100U, 20U)).status ==
         kinetic::pipeline::ProcessStatus::Applied);
  pipeline.evaluateDensity(4.0F);

  kinetic::pde::PdeForcingConfig config{};
  config.dx_ticks = 1.0F;
  config.density_scale_lots_per_tick = 2.0F;
  config.ofi_scale_lots = 10.0F;
  config.imbalance_weight = 0.5F;
  config.ofi_weight = 0.5F;
  config.drift_gain_ticks_per_second = 2.0F;
  config.gradient_gain_ticks_per_second = 0.25F;
  config.max_abs_velocity_ticks_per_second = 3.0F;
  config.pressure_mass_rate_lots_per_second = 10.0F;
  config.max_abs_source_rate_lots_per_tick_per_second = 1.0F;

  const auto plan =
      decltype(pipeline)::buildPdeForcingExecutionPlan(config, 9U);
  auto activation = pipeline.activatePdeForcingExecutionPlan(plan);
  assert(activation.activated());
  assert(pipeline.activePdeForcingPlanGeneration() == 9U);

  activation = pipeline.activatePdeForcingExecutionPlan(plan);
  assert(activation.status ==
         kinetic::pipeline::PdePlanActivationStatus::StaleGeneration);

  config.dx_ticks = 0.5F;
  const auto incompatible =
      decltype(pipeline)::buildPdeForcingExecutionPlan(config, 10U);
  activation = pipeline.activatePdeForcingExecutionPlan(incompatible);
  assert(activation.status ==
         kinetic::pipeline::PdePlanActivationStatus::IncompatibleSolver);
  assert(pipeline.activePdeForcingPlanGeneration() == 9U);

  const auto before = pipeline.pdeState().rho;
  advance = pipeline.advancePdeWithActivePlan(0.01);
  assert(advance.applied());
  assert(advance.plan_generation == 9U);
  assert(advance.forcing.applied());
  assert(advance.step.status == kinetic::pde::StepStatus::Applied);
  assert(pipeline.pdeState().rho != before);
  assert(pipeline.pdeForcing().velocity[128U] != 0.0F);

  const auto committed_state = pipeline.pdeState().rho;
  const auto committed_forcing = pipeline.pdeForcing();
  config.dx_ticks = 1.0F;
  config.drift_gain_ticks_per_second = 100.0F;
  config.max_abs_velocity_ticks_per_second = 100.0F;
  const auto unstable =
      decltype(pipeline)::buildPdeForcingExecutionPlan(config, 11U);
  assert(pipeline.activatePdeForcingExecutionPlan(unstable).activated());
  advance = pipeline.advancePdeWithActivePlan(0.01);
  assert(advance.status == kinetic::pipeline::PipelinePdeStatus::StepRejected);
  assert(advance.step.status == kinetic::pde::StepStatus::CflViolation);
  assert(pipeline.pdeState().rho == committed_state);
  assert(pipeline.pdeForcing().velocity == committed_forcing.velocity);

  kinetic::pde::PdeAcceptanceBudget strict_budget{};
  strict_budget.max_cfl_number = 1.0e-4;
  const auto strict =
      decltype(pipeline)::buildPdeForcingExecutionPlan(config, 12U);
  assert(pipeline.activatePdeForcingExecutionPlan(strict, strict_budget)
             .activated());
  advance = pipeline.advancePdeWithActivePlan(0.001);
  assert(advance.status ==
         kinetic::pipeline::PipelinePdeStatus::AcceptanceRejected);
  assert(advance.acceptance.status ==
         kinetic::pde::PdeAcceptanceStatus::CflBudgetExceeded);
  assert(pipeline.pdeState().rho == committed_state);
  assert(pipeline.pdeForcing().velocity == committed_forcing.velocity);

  kinetic::pde::PdeAcceptanceBudget invalid_budget{};
  invalid_budget.max_cfl_number = 0.0;
  const auto rejected_budget_plan =
      decltype(pipeline)::buildPdeForcingExecutionPlan(config, 13U);
  activation = pipeline.activatePdeForcingExecutionPlan(rejected_budget_plan,
                                                        invalid_budget);
  assert(activation.status ==
         kinetic::pipeline::PdePlanActivationStatus::InvalidAcceptanceBudget);
  assert(pipeline.activePdeForcingPlanGeneration() == 12U);

  assert(pipeline.processEvent(7U, bid(3U, 101U, 1U)).status ==
         kinetic::pipeline::ProcessStatus::Gap);
  advance = pipeline.advancePdeWithActivePlan(0.001);
  assert(advance.status ==
         kinetic::pipeline::PipelinePdeStatus::ResyncRequired);

  const auto &counters = pipeline.pdeTelemetry().counters;
  assert(counters.plan_activation_attempts == 6U);
  assert(counters.plan_activations == 3U);
  assert(counters.stale_plan_activations == 1U);
  assert(counters.incompatible_solver_activations == 1U);
  assert(counters.invalid_acceptance_budget_activations == 1U);
  assert(counters.advance_attempts == 5U);
  assert(counters.advances_applied == 1U);
  assert(counters.step_rejections == 1U);
  assert(counters.acceptance_rejections == 1U);
  assert(counters.cfl_budget_rejections == 1U);
  assert(counters.resync_rejections == 1U);
  assert(pipeline.pdeTelemetry().last_result_sequence == 5U);
  return 0;
}
