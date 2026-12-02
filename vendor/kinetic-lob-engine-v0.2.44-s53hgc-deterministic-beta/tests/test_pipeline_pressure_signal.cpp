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

kinetic::features::OfiDeploymentEvidence ofiEvidence() noexcept {
  kinetic::features::OfiDeploymentEvidence value{};
  value.plan_generation = 1U;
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

kinetic::features::PressureDeploymentEvidence pressureEvidence() noexcept {
  kinetic::features::PressureDeploymentEvidence value{};
  value.pressure_plan_generation = 10U;
  value.ofi_plan_generation = 1U;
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

kinetic::contract::CanonicalRecord add(const std::uint64_t sequence,
                                       const std::uint64_t size) noexcept {
  kinetic::contract::CanonicalRecord record{};
  record.kinetic_sequence = sequence;
  record.feed_sequence = sequence;
  record.instrument_id = 42U;
  record.event_type = kinetic::contract::EventType::Add;
  record.side = kinetic::contract::Side::Bid;
  record.order_id = sequence;
  record.price_ticks = 0;
  record.size_lots = size;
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
  using kinetic::pipeline::PipelinePressureSignalStatus;
  using kinetic::pipeline::PressureSignalPlanActivationStatus;
  using kinetic::signal::PressureRegime;

  kinetic::pde::PdeParameters parameters{};
  parameters.dx = 1.0F;
  Pipeline pipeline(parameters);
  kinetic::signal::PressureSignalConfig signal_config{};
  const auto premature_signal =
      Pipeline::buildPressureSignalPlan(signal_config, 20U, 10U);
  assert(pipeline.activatePressureSignalPlan(premature_signal).status ==
         PressureSignalPlanActivationStatus::NoQualifiedPressure);

  kinetic::features::OfiDeploymentBudget ofi_budget{};
  const auto ofi = Pipeline::buildMultiHorizonOfiPlan(ofiConfig(), 1U);
  assert(pipeline
             .activateQualifiedMultiHorizonOfiPlan(ofi, ofi_budget,
                                                   ofiEvidence(), 1'000U)
             .activated());
  kinetic::features::MultiHorizonPressureConfig pressure_config{};
  const auto pressure =
      Pipeline::buildMultiHorizonPressurePlan(pressure_config, 10U, 1U);
  kinetic::features::PressureDeploymentBudget pressure_budget{};
  assert(pipeline
             .activateQualifiedMultiHorizonPressurePlan(
                 pressure, pressure_budget, pressureEvidence())
             .activated());

  const auto wrong_signal =
      Pipeline::buildPressureSignalPlan(signal_config, 20U, 11U);
  assert(pipeline.activatePressureSignalPlan(wrong_signal).status ==
         PressureSignalPlanActivationStatus::PressureGenerationMismatch);
  assert(pipeline.activatePressureSignalPlan(premature_signal).activated());
  assert(pipeline.activePressureSignalPlanGeneration() == 20U);
  assert(pipeline.evaluatePressureSignal().status ==
         PipelinePressureSignalStatus::SignalRejected);

  assert(pipeline.processEvent(7U, add(1U, 500U), 1'100U).status ==
         kinetic::pipeline::ProcessStatus::Applied);
  auto result = pipeline.evaluatePressureSignal();
  assert(result.applied());
  assert(result.signal.regime == PressureRegime::BidDominant);
  assert(result.signal.kinetic_sequence == 1U);
  assert(pipeline.evaluatePressureSignal().status ==
         PipelinePressureSignalStatus::SignalRejected);

  const std::array seed{add(500U, 100U)};
  assert(pipeline.restoreFromSnapshot(snapshot(), seed, 1'200U));
  result = pipeline.evaluatePressureSignal();
  assert(result.applied());
  assert(result.signal.regime == PressureRegime::Neutral);
  assert(result.signal.kinetic_sequence == 100U);

  const auto pressure2 =
      Pipeline::buildMultiHorizonPressurePlan(pressure_config, 11U, 1U);
  auto evidence2 = pressureEvidence();
  evidence2.pressure_plan_generation = 11U;
  assert(pipeline
             .activateQualifiedMultiHorizonPressurePlan(
                 pressure2, pressure_budget, evidence2)
             .activated());
  assert(pipeline.activePressureSignalPlanGeneration() == 0U);
  assert(pipeline.evaluatePressureSignal().status ==
         PipelinePressureSignalStatus::NoActivePlan);

  const auto &counters = pipeline.pressureSignalTelemetry().counters;
  assert(counters.plan_activation_attempts == 3U);
  assert(counters.plan_activations == 1U);
  assert(counters.no_qualified_pressure_activations == 1U);
  assert(counters.pressure_generation_activation_mismatches == 1U);
  assert(counters.plan_revocations == 1U);
  assert(counters.state_resets == 1U);
  assert(counters.evaluation_attempts == 5U);
  assert(counters.evaluations_applied == 2U);
  assert(counters.signal_rejections == 2U);
  assert(counters.sequence_regression_rejections == 1U);
  assert(counters.invalid_sequence_rejections == 1U);
  assert(counters.no_active_plan == 1U);
  return 0;
}
