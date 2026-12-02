#include "kinetic/features/OfiDeploymentGate.h"

#include <cassert>

namespace {

kinetic::features::MultiHorizonOfiPlan plan() noexcept {
  kinetic::features::MultiHorizonOfiConfig config{};
  config.horizon_count = 3U;
  return kinetic::features::MultiHorizonOfiAccumulator::buildPlan(config, 7U);
}

kinetic::features::OfiDeploymentEvidence evidence() noexcept {
  kinetic::features::OfiDeploymentEvidence value{};
  value.plan_generation = 7U;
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

} // namespace

int main() {
  using kinetic::features::OfiDeploymentBudget;
  using kinetic::features::OfiDeploymentGate;
  using kinetic::features::OfiDeploymentStatus;

  const auto qualified_plan = plan();
  OfiDeploymentBudget budget{};
  auto proof = evidence();
  assert(OfiDeploymentGate::validBudget(budget));
  assert(OfiDeploymentGate::evaluate(qualified_plan, budget, proof).accepted());

  auto invalid_budget = budget;
  invalid_budget.maximum_horizon_count = 0U;
  assert(!OfiDeploymentGate::validBudget(invalid_budget));
  assert(OfiDeploymentGate::evaluate(qualified_plan, invalid_budget, proof)
             .status == OfiDeploymentStatus::InvalidBudget);

  auto invalid = proof;
  invalid.pipeline_p99_ns = invalid.pipeline_p50_ns - 1U;
  assert(OfiDeploymentGate::evaluate(qualified_plan, budget, invalid).status ==
         OfiDeploymentStatus::InvalidEvidence);

  auto rejected = proof;
  rejected.plan_generation = 8U;
  assert(OfiDeploymentGate::evaluate(qualified_plan, budget, rejected).status ==
         OfiDeploymentStatus::GenerationMismatch);
  rejected = proof;
  rejected.horizon_count = 2U;
  assert(OfiDeploymentGate::evaluate(qualified_plan, budget, rejected).status ==
         OfiDeploymentStatus::HorizonCountMismatch);
  rejected = proof;
  auto limited = budget;
  limited.maximum_horizon_count = 2U;
  assert(
      OfiDeploymentGate::evaluate(qualified_plan, limited, rejected).status ==
      OfiDeploymentStatus::HorizonCountExceeded);
  rejected = proof;
  rejected.sample_count = budget.minimum_sample_count - 1U;
  assert(OfiDeploymentGate::evaluate(qualified_plan, budget, rejected).status ==
         OfiDeploymentStatus::InsufficientSamples);
  rejected = proof;
  rejected.owner_thread_affinity = false;
  assert(OfiDeploymentGate::evaluate(qualified_plan, budget, rejected).status ==
         OfiDeploymentStatus::AffinityRequired);
  rejected = proof;
  rejected.target_host_qualified = false;
  assert(OfiDeploymentGate::evaluate(qualified_plan, budget, rejected).status ==
         OfiDeploymentStatus::TargetHostRequired);
  rejected = proof;
  rejected.sanitizers_qualified = false;
  assert(OfiDeploymentGate::evaluate(qualified_plan, budget, rejected).status ==
         OfiDeploymentStatus::SanitizerQualificationRequired);

  rejected = proof;
  rejected.direct_p50_ns = budget.maximum_direct_p50_ns + 1U;
  rejected.direct_p99_ns = rejected.direct_p50_ns;
  assert(OfiDeploymentGate::evaluate(qualified_plan, budget, rejected).status ==
         OfiDeploymentStatus::DirectP50Exceeded);
  rejected = proof;
  rejected.direct_p99_ns = budget.maximum_direct_p99_ns + 1U;
  assert(OfiDeploymentGate::evaluate(qualified_plan, budget, rejected).status ==
         OfiDeploymentStatus::DirectP99Exceeded);
  rejected = proof;
  rejected.pipeline_p50_ns = budget.maximum_pipeline_p50_ns + 1U;
  rejected.pipeline_p99_ns = rejected.pipeline_p50_ns;
  rejected.pipeline_p999_ns = rejected.pipeline_p99_ns;
  assert(OfiDeploymentGate::evaluate(qualified_plan, budget, rejected).status ==
         OfiDeploymentStatus::PipelineP50Exceeded);
  rejected = proof;
  rejected.pipeline_p99_ns = budget.maximum_pipeline_p99_ns + 1U;
  rejected.pipeline_p999_ns = rejected.pipeline_p99_ns;
  assert(OfiDeploymentGate::evaluate(qualified_plan, budget, rejected).status ==
         OfiDeploymentStatus::PipelineP99Exceeded);
  rejected = proof;
  rejected.pipeline_p999_ns = budget.maximum_pipeline_p999_ns + 1U;
  assert(OfiDeploymentGate::evaluate(qualified_plan, budget, rejected).status ==
         OfiDeploymentStatus::PipelineP999Exceeded);
  rejected = proof;
  rejected.incremental_p50_ns = budget.maximum_incremental_p50_ns + 1U;
  assert(OfiDeploymentGate::evaluate(qualified_plan, budget, rejected).status ==
         OfiDeploymentStatus::IncrementalP50Exceeded);
  return 0;
}
