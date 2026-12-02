#include "kinetic/pipeline/KineticPipeline.h"

#include <array>
#include <cassert>
#include <cstdint>

namespace {

using Pipeline = kinetic::pipeline::KineticPipeline<16U>;

kinetic::features::MultiHorizonOfiConfig ofiConfig() noexcept {
  kinetic::features::MultiHorizonOfiConfig config{};
  config.half_life_ns = {100U, 200U, 400U, 0U};
  config.horizon_count = 3U;
  return config;
}

kinetic::features::OfiDeploymentEvidence
ofiEvidence(const std::uint64_t generation) noexcept {
  kinetic::features::OfiDeploymentEvidence value{};
  value.plan_generation = generation;
  value.horizon_count = 3U;
  value.sample_count = 20'000U;
  value.direct_p50_ns = 24U;
  value.direct_p99_ns = 30U;
  value.pipeline_p50_ns = 120U;
  value.pipeline_p99_ns = 180U;
  value.pipeline_p999_ns = 300U;
  value.incremental_p50_ns = 10U;
  value.owner_thread_affinity = true;
  value.target_host_qualified = true;
  value.sanitizers_qualified = true;
  return value;
}

kinetic::features::PressureDeploymentEvidence
pressureEvidence(const std::uint64_t pressure_generation,
                 const std::uint64_t ofi_generation) noexcept {
  kinetic::features::PressureDeploymentEvidence value{};
  value.pressure_plan_generation = pressure_generation;
  value.ofi_plan_generation = ofi_generation;
  value.horizon_count = 3U;
  value.sample_count = 100'000U;
  value.direct_p50_ns = 15U;
  value.direct_p99_ns = 25U;
  value.direct_p999_ns = 40U;
  value.pipeline_p50_ns = 45U;
  value.pipeline_p99_ns = 75U;
  value.pipeline_p999_ns = 150U;
  value.ownership_p50_ns = 30U;
  value.owner_thread_affinity = true;
  value.target_host_qualified = true;
  value.sanitizers_qualified = true;
  return value;
}

kinetic::contract::CanonicalRecord add(const std::uint64_t sequence) noexcept {
  kinetic::contract::CanonicalRecord record{};
  record.kinetic_sequence = sequence;
  record.feed_sequence = sequence;
  record.instrument_id = 42U;
  record.event_type = kinetic::contract::EventType::Add;
  record.side = kinetic::contract::Side::Bid;
  record.order_id = sequence;
  record.price_ticks = 0;
  record.size_lots = 100U;
  return record;
}

kinetic::snapshot::SnapshotData snapshot() noexcept {
  kinetic::snapshot::SnapshotData value{};
  value.session_id = 7U;
  value.snapshot_sequence = 100U;
  value.source_commit_sequence = 100U;
  value.origin_tick = -128;
  value.rho.fill(0.25F);
  return value;
}

} // namespace

int main() {
  using kinetic::pipeline::PipelinePressureStatus;

  kinetic::pde::PdeParameters parameters{};
  parameters.dx = 1.0F;
  Pipeline pipeline(parameters);
  kinetic::features::OfiDeploymentBudget ofi_budget{};
  const auto ofi1 = Pipeline::buildMultiHorizonOfiPlan(ofiConfig(), 1U);
  assert(pipeline
             .activateQualifiedMultiHorizonOfiPlan(ofi1, ofi_budget,
                                                   ofiEvidence(1U), 1'000U)
             .activated());

  kinetic::features::MultiHorizonPressureConfig config{};
  const auto plan1 = Pipeline::buildMultiHorizonPressurePlan(config, 10U, 1U);
  assert(pipeline.activateMultiHorizonPressurePlan(plan1).activated());
  assert(!pipeline.pressureDownstreamReady());
  assert(pipeline.evaluateQualifiedMultiHorizonPressure().status ==
         PipelinePressureStatus::DeploymentNotReady);

  kinetic::features::PressureDeploymentBudget pressure_budget{};
  auto bad_evidence = pressureEvidence(10U, 1U);
  bad_evidence.target_host_qualified = false;
  auto activation = pipeline.activateQualifiedMultiHorizonPressurePlan(
      plan1, pressure_budget, bad_evidence);
  assert(!activation.activated());
  assert(pipeline.activePressurePlanGeneration() == 10U);
  assert(!pipeline.pressureDownstreamReady());

  const auto plan2 = Pipeline::buildMultiHorizonPressurePlan(config, 11U, 1U);
  activation = pipeline.activateQualifiedMultiHorizonPressurePlan(
      plan2, pressure_budget, pressureEvidence(11U, 1U));
  assert(activation.activated());
  assert(pipeline.pressureDownstreamReady());
  assert(pipeline.qualifiedPressureGeneration() == 11U);

  assert(pipeline.processEvent(7U, add(1U), 1'100U).status ==
         kinetic::pipeline::ProcessStatus::Applied);
  assert(pipeline.evaluateQualifiedMultiHorizonPressure().applied());

  const std::array seed{add(500U)};
  assert(pipeline.restoreFromSnapshot(snapshot(), seed, 1'200U));
  assert(pipeline.pressureDownstreamReady());
  assert(pipeline.evaluateQualifiedMultiHorizonPressure().applied());

  const auto plan3 = Pipeline::buildMultiHorizonPressurePlan(config, 12U, 1U);
  bad_evidence = pressureEvidence(12U, 1U);
  bad_evidence.pipeline_p99_ns = pressure_budget.maximum_pipeline_p99_ns + 1U;
  bad_evidence.pipeline_p999_ns = bad_evidence.pipeline_p99_ns;
  activation = pipeline.activateQualifiedMultiHorizonPressurePlan(
      plan3, pressure_budget, bad_evidence);
  assert(!activation.activated());
  assert(pipeline.activePressurePlanGeneration() == 11U);
  assert(pipeline.pressureDownstreamReady());

  const auto ofi2 = Pipeline::buildMultiHorizonOfiPlan(ofiConfig(), 2U);
  assert(pipeline
             .activateQualifiedMultiHorizonOfiPlan(ofi2, ofi_budget,
                                                   ofiEvidence(2U), 1'300U)
             .activated());
  assert(!pipeline.pressureDownstreamReady());
  assert(pipeline.activePressurePlanGeneration() == 0U);
  assert(pipeline.evaluateQualifiedMultiHorizonPressure().status ==
         PipelinePressureStatus::DeploymentNotReady);

  const auto &counters = pipeline.pressureTelemetry().counters;
  assert(counters.qualification_attempts == 3U);
  assert(counters.qualifications_accepted == 1U);
  assert(counters.qualifications_rejected == 2U);
  assert(counters.plan_revocations == 1U);
  assert(counters.deployment_not_ready_rejections == 2U);
  return 0;
}
