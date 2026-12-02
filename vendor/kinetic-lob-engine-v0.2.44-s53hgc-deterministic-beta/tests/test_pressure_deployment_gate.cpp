#include "kinetic/features/PressureDeploymentGate.h"

#include <cassert>

namespace {

kinetic::features::MultiHorizonPressurePlan plan() noexcept {
  kinetic::features::MultiHorizonPressureConfig config{};
  return kinetic::features::MultiHorizonPressureModel::buildPlan(config, 11U,
                                                                 7U);
}

kinetic::features::PressureDeploymentEvidence evidence() noexcept {
  kinetic::features::PressureDeploymentEvidence value{};
  value.pressure_plan_generation = 11U;
  value.ofi_plan_generation = 7U;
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

} // namespace

int main() {
  using kinetic::features::PressureDeploymentBudget;
  using kinetic::features::PressureDeploymentGate;
  using kinetic::features::PressureDeploymentStatus;

  const auto qualified_plan = plan();
  PressureDeploymentBudget budget{};
  auto proof = evidence();
  assert(PressureDeploymentGate::validBudget(budget));
  assert(PressureDeploymentGate::evaluate(qualified_plan, budget, proof)
             .accepted());

  auto invalid_budget = budget;
  invalid_budget.maximum_direct_p999_ns =
      invalid_budget.maximum_direct_p99_ns - 1U;
  assert(!PressureDeploymentGate::validBudget(invalid_budget));
  assert(PressureDeploymentGate::evaluate(qualified_plan, invalid_budget, proof)
             .status == PressureDeploymentStatus::InvalidBudget);

  auto rejected = proof;
  rejected.pipeline_p99_ns = rejected.pipeline_p50_ns - 1U;
  assert(PressureDeploymentGate::evaluate(qualified_plan, budget, rejected)
             .status == PressureDeploymentStatus::InvalidEvidence);
  rejected = proof;
  rejected.pressure_plan_generation = 12U;
  assert(PressureDeploymentGate::evaluate(qualified_plan, budget, rejected)
             .status == PressureDeploymentStatus::PressureGenerationMismatch);
  rejected = proof;
  rejected.ofi_plan_generation = 8U;
  assert(PressureDeploymentGate::evaluate(qualified_plan, budget, rejected)
             .status == PressureDeploymentStatus::OfiGenerationMismatch);
  rejected = proof;
  rejected.horizon_count = 2U;
  assert(PressureDeploymentGate::evaluate(qualified_plan, budget, rejected)
             .status == PressureDeploymentStatus::HorizonCountMismatch);
  auto limited = budget;
  limited.maximum_horizon_count = 2U;
  assert(
      PressureDeploymentGate::evaluate(qualified_plan, limited, proof).status ==
      PressureDeploymentStatus::HorizonCountExceeded);
  rejected = proof;
  rejected.sample_count = budget.minimum_sample_count - 1U;
  assert(PressureDeploymentGate::evaluate(qualified_plan, budget, rejected)
             .status == PressureDeploymentStatus::InsufficientSamples);
  rejected = proof;
  rejected.owner_thread_affinity = false;
  assert(PressureDeploymentGate::evaluate(qualified_plan, budget, rejected)
             .status == PressureDeploymentStatus::AffinityRequired);
  rejected = proof;
  rejected.target_host_qualified = false;
  assert(PressureDeploymentGate::evaluate(qualified_plan, budget, rejected)
             .status == PressureDeploymentStatus::TargetHostRequired);
  rejected = proof;
  rejected.sanitizers_qualified = false;
  assert(PressureDeploymentGate::evaluate(qualified_plan, budget, rejected)
             .status ==
         PressureDeploymentStatus::SanitizerQualificationRequired);

  rejected = proof;
  rejected.direct_p50_ns = budget.maximum_direct_p50_ns + 1U;
  rejected.direct_p99_ns = rejected.direct_p50_ns;
  assert(PressureDeploymentGate::evaluate(qualified_plan, budget, rejected)
             .status == PressureDeploymentStatus::DirectP50Exceeded);
  rejected = proof;
  rejected.direct_p99_ns = budget.maximum_direct_p99_ns + 1U;
  rejected.direct_p999_ns = rejected.direct_p99_ns;
  assert(PressureDeploymentGate::evaluate(qualified_plan, budget, rejected)
             .status == PressureDeploymentStatus::DirectP99Exceeded);
  rejected = proof;
  rejected.direct_p999_ns = budget.maximum_direct_p999_ns + 1U;
  assert(PressureDeploymentGate::evaluate(qualified_plan, budget, rejected)
             .status == PressureDeploymentStatus::DirectP999Exceeded);
  rejected = proof;
  rejected.pipeline_p50_ns = budget.maximum_pipeline_p50_ns + 1U;
  rejected.pipeline_p99_ns = rejected.pipeline_p50_ns;
  rejected.pipeline_p999_ns = rejected.pipeline_p99_ns;
  assert(PressureDeploymentGate::evaluate(qualified_plan, budget, rejected)
             .status == PressureDeploymentStatus::PipelineP50Exceeded);
  rejected = proof;
  rejected.pipeline_p99_ns = budget.maximum_pipeline_p99_ns + 1U;
  rejected.pipeline_p999_ns = rejected.pipeline_p99_ns;
  assert(PressureDeploymentGate::evaluate(qualified_plan, budget, rejected)
             .status == PressureDeploymentStatus::PipelineP99Exceeded);
  rejected = proof;
  rejected.pipeline_p999_ns = budget.maximum_pipeline_p999_ns + 1U;
  assert(PressureDeploymentGate::evaluate(qualified_plan, budget, rejected)
             .status == PressureDeploymentStatus::PipelineP999Exceeded);
  rejected = proof;
  rejected.ownership_p50_ns = budget.maximum_ownership_p50_ns + 1U;
  assert(PressureDeploymentGate::evaluate(qualified_plan, budget, rejected)
             .status == PressureDeploymentStatus::OwnershipP50Exceeded);
  return 0;
}
