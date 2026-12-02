#include "kinetic/pipeline/KineticPipeline.h"

#include <array>
#include <cassert>
#include <cstdint>

namespace {

using Pipeline = kinetic::pipeline::KineticPipeline<16U>;

kinetic::features::MultiHorizonOfiConfig config() noexcept {
  kinetic::features::MultiHorizonOfiConfig value{};
  value.half_life_ns = {100U, 200U, 400U, 0U};
  value.horizon_count = 3U;
  return value;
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
  record.size_lots = 8U;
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
  kinetic::pde::PdeParameters parameters{};
  parameters.dx = 1.0F;
  Pipeline pipeline(parameters);
  kinetic::features::OfiDeploymentBudget budget{};

  const auto plan1 = Pipeline::buildMultiHorizonOfiPlan(config(), 1U);
  auto activation = pipeline.activateQualifiedMultiHorizonOfiPlan(
      plan1, budget, evidence(1U), 1'000U);
  assert(activation.activated());
  assert(pipeline.multiHorizonDownstreamReady());
  assert(pipeline.qualifiedOfiGeneration() == 1U);
  assert(pipeline.processEvent(7U, add(1U), 1'100U).status ==
         kinetic::pipeline::ProcessStatus::Applied);

  const std::array seed{add(500U)};
  assert(pipeline.restoreFromSnapshot(snapshot(), seed, 1'200U));
  assert(pipeline.multiHorizonDownstreamReady());

  const auto plan2 = Pipeline::buildMultiHorizonOfiPlan(config(), 2U);
  auto bad_evidence = evidence(2U);
  bad_evidence.target_host_qualified = false;
  activation = pipeline.activateQualifiedMultiHorizonOfiPlan(
      plan2, budget, bad_evidence, 1'300U);
  assert(!activation.activated());
  assert(activation.deployment.status ==
         kinetic::features::OfiDeploymentStatus::TargetHostRequired);
  assert(pipeline.activeOfiPlanGeneration() == 1U);
  assert(pipeline.multiHorizonDownstreamReady());

  assert(pipeline.activateMultiHorizonOfiPlan(plan2, 1'300U).activated());
  assert(!pipeline.multiHorizonDownstreamReady());
  assert(pipeline.qualifiedOfiGeneration() == 0U);

  const auto plan3 = Pipeline::buildMultiHorizonOfiPlan(config(), 3U);
  activation = pipeline.activateQualifiedMultiHorizonOfiPlan(
      plan3, budget, evidence(3U), 1'400U);
  assert(activation.activated());
  assert(pipeline.multiHorizonDownstreamReady());
  assert(pipeline.qualifiedOfiGeneration() == 3U);

  kinetic::features::DecayedOfiConfig single_config{};
  const auto single = Pipeline::buildOfiDecayPlan(single_config, 4U);
  assert(pipeline.activateOfiDecayPlan(single, 1'500U).activated());
  assert(!pipeline.multiHorizonDownstreamReady());

  const auto &counters = pipeline.featureTelemetry().counters;
  assert(counters.qualification_attempts == 3U);
  assert(counters.qualifications_accepted == 2U);
  assert(counters.qualifications_rejected == 1U);
  return 0;
}
