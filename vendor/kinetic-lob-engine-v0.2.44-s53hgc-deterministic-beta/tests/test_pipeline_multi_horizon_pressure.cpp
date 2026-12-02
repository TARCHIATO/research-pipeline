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
evidence(const std::uint64_t generation) noexcept {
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
  using kinetic::pipeline::PressurePlanActivationStatus;

  kinetic::pde::PdeParameters parameters{};
  parameters.dx = 1.0F;
  Pipeline pipeline(parameters);
  kinetic::features::MultiHorizonPressureConfig pressure_config{};

  const auto unqualified_pressure =
      Pipeline::buildMultiHorizonPressurePlan(pressure_config, 1U, 1U);
  assert(
      pipeline.activateMultiHorizonPressurePlan(unqualified_pressure).status ==
      PressurePlanActivationStatus::NoQualifiedOfi);
  assert(pipeline.evaluateMultiHorizonPressure().status ==
         PipelinePressureStatus::NoActivePlan);

  kinetic::features::OfiDeploymentBudget budget{};
  const auto ofi1 = Pipeline::buildMultiHorizonOfiPlan(ofiConfig(), 1U);
  assert(pipeline
             .activateQualifiedMultiHorizonOfiPlan(ofi1, budget, evidence(1U),
                                                   1'000U)
             .activated());

  const auto wrong_ofi =
      Pipeline::buildMultiHorizonPressurePlan(pressure_config, 1U, 2U);
  assert(pipeline.activateMultiHorizonPressurePlan(wrong_ofi).status ==
         PressurePlanActivationStatus::OfiGenerationMismatch);
  assert(pipeline.activateMultiHorizonPressurePlan(unqualified_pressure)
             .activated());
  assert(pipeline.activePressurePlanGeneration() == 1U);

  assert(pipeline.processEvent(7U, add(1U), 1'100U).status ==
         kinetic::pipeline::ProcessStatus::Applied);
  auto pressure = pipeline.evaluateMultiHorizonPressure();
  assert(pressure.applied());
  assert(pressure.projection.pressure > 0.0);
  assert(pressure.projection.ofi_generation == 1U);

  const auto stale =
      Pipeline::buildMultiHorizonPressurePlan(pressure_config, 1U, 1U);
  assert(pipeline.activateMultiHorizonPressurePlan(stale).status ==
         PressurePlanActivationStatus::StaleGeneration);
  assert(pipeline.activePressurePlanGeneration() == 1U);

  assert(pipeline.processEvent(7U, add(3U), 1'200U).status ==
         kinetic::pipeline::ProcessStatus::Gap);
  assert(pipeline.evaluateMultiHorizonPressure().status ==
         PipelinePressureStatus::ResyncRequired);

  const std::array seed{add(500U)};
  assert(pipeline.restoreFromSnapshot(snapshot(), seed, 1'300U));
  assert(pipeline.evaluateMultiHorizonPressure().applied());

  const auto ofi2 = Pipeline::buildMultiHorizonOfiPlan(ofiConfig(), 2U);
  assert(pipeline.activateMultiHorizonOfiPlan(ofi2, 1'400U).activated());
  assert(pipeline.activePressurePlanGeneration() == 0U);
  assert(pipeline.evaluateMultiHorizonPressure().status ==
         PipelinePressureStatus::NoActivePlan);

  const auto ofi3 = Pipeline::buildMultiHorizonOfiPlan(ofiConfig(), 3U);
  assert(pipeline
             .activateQualifiedMultiHorizonOfiPlan(ofi3, budget, evidence(3U),
                                                   1'500U)
             .activated());
  const auto pressure3 =
      Pipeline::buildMultiHorizonPressurePlan(pressure_config, 2U, 3U);
  assert(pipeline.activateMultiHorizonPressurePlan(pressure3).activated());
  assert(pipeline.evaluateMultiHorizonPressure().applied());

  const auto &telemetry = pipeline.pressureTelemetry();
  assert(telemetry.counters.plan_activation_attempts == 5U);
  assert(telemetry.counters.plan_activations == 2U);
  assert(telemetry.counters.no_qualified_ofi_activations == 1U);
  assert(telemetry.counters.ofi_generation_activation_mismatches == 1U);
  assert(telemetry.counters.stale_plan_activations == 1U);
  assert(telemetry.counters.plan_revocations == 1U);
  assert(telemetry.counters.evaluation_attempts == 6U);
  assert(telemetry.counters.evaluations_applied == 3U);
  assert(telemetry.counters.no_active_plan == 2U);
  assert(telemetry.counters.resync_rejections == 1U);
  assert(telemetry.has_last_result);
  assert(telemetry.last_result_sequence == 6U);
  return 0;
}
