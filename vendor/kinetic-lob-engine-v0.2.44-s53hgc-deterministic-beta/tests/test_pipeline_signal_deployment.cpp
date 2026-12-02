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

kinetic::features::PressureDeploymentEvidence
pressureEvidence(const std::uint64_t generation) noexcept {
  kinetic::features::PressureDeploymentEvidence value{};
  value.pressure_plan_generation = generation;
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

kinetic::signal::SignalDeploymentEvidence
signalEvidence(const std::uint64_t signal_generation,
               const std::uint64_t pressure_generation) noexcept {
  kinetic::signal::SignalDeploymentEvidence value{};
  value.signal_plan_generation = signal_generation;
  value.pressure_plan_generation = pressure_generation;
  value.sample_count = 100'000U;
  value.direct_p50_ns = 30U;
  value.direct_p99_ns = 50U;
  value.event_p50_ns = 150U;
  value.event_p99_ns = 250U;
  value.end_to_end_p50_ns = 300U;
  value.end_to_end_p99_ns = 500U;
  value.end_to_end_p999_ns = 750U;
  value.incremental_p50_ns = 150U;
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
  record.size_lots = 500U;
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

  kinetic::pde::PdeParameters parameters{};
  parameters.dx = 1.0F;
  Pipeline pipeline(parameters);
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
                 pressure, pressure_budget, pressureEvidence(10U))
             .activated());

  kinetic::signal::PressureSignalConfig signal_config{};
  const auto signal20 =
      Pipeline::buildPressureSignalPlan(signal_config, 20U, 10U);
  assert(pipeline.activatePressureSignalPlan(signal20).activated());
  assert(!pipeline.pressureSignalDownstreamReady());
  assert(pipeline.evaluatePublishablePressureSignal().status ==
         PipelinePressureSignalStatus::DeploymentNotReady);

  kinetic::signal::SignalDeploymentBudget signal_budget{};
  const auto signal21 =
      Pipeline::buildPressureSignalPlan(signal_config, 21U, 10U);
  auto bad_evidence = signalEvidence(21U, 10U);
  bad_evidence.target_host_qualified = false;
  auto activation = pipeline.activateQualifiedPressureSignalPlan(
      signal21, signal_budget, bad_evidence);
  assert(!activation.activated());
  assert(pipeline.activePressureSignalPlanGeneration() == 20U);
  assert(!pipeline.pressureSignalDownstreamReady());

  activation = pipeline.activateQualifiedPressureSignalPlan(
      signal21, signal_budget, signalEvidence(21U, 10U));
  assert(activation.activated());
  assert(pipeline.pressureSignalDownstreamReady());
  assert(pipeline.qualifiedPressureSignalGeneration() == 21U);
  assert(pipeline.processEvent(7U, add(1U), 1'100U).status ==
         kinetic::pipeline::ProcessStatus::Applied);
  assert(pipeline.evaluatePublishablePressureSignal().applied());

  const std::array seed{add(500U)};
  assert(pipeline.restoreFromSnapshot(snapshot(), seed, 1'200U));
  assert(pipeline.pressureSignalDownstreamReady());
  assert(pipeline.evaluatePublishablePressureSignal().applied());

  const auto signal22 =
      Pipeline::buildPressureSignalPlan(signal_config, 22U, 10U);
  bad_evidence = signalEvidence(22U, 10U);
  bad_evidence.end_to_end_p99_ns = signal_budget.maximum_end_to_end_p99_ns + 1U;
  bad_evidence.end_to_end_p999_ns = bad_evidence.end_to_end_p99_ns;
  activation = pipeline.activateQualifiedPressureSignalPlan(
      signal22, signal_budget, bad_evidence);
  assert(!activation.activated());
  assert(pipeline.activePressureSignalPlanGeneration() == 21U);
  assert(pipeline.pressureSignalDownstreamReady());

  const auto pressure2 =
      Pipeline::buildMultiHorizonPressurePlan(pressure_config, 11U, 1U);
  assert(pipeline
             .activateQualifiedMultiHorizonPressurePlan(
                 pressure2, pressure_budget, pressureEvidence(11U))
             .activated());
  assert(!pipeline.pressureSignalDownstreamReady());
  assert(pipeline.activePressureSignalPlanGeneration() == 0U);
  assert(pipeline.evaluatePublishablePressureSignal().status ==
         PipelinePressureSignalStatus::DeploymentNotReady);

  const auto &counters = pipeline.pressureSignalTelemetry().counters;
  assert(counters.qualification_attempts == 3U);
  assert(counters.qualifications_accepted == 1U);
  assert(counters.qualifications_rejected == 2U);
  assert(counters.plan_revocations == 1U);
  assert(counters.deployment_not_ready_rejections == 2U);
  return 0;
}
