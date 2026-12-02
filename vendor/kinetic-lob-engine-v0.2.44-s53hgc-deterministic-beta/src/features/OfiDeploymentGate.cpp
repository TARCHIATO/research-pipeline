#include "kinetic/features/OfiDeploymentGate.h"

namespace kinetic::features {

bool OfiDeploymentGate::validBudget(
    const OfiDeploymentBudget &budget) noexcept {
  return budget.maximum_horizon_count != 0U &&
         budget.maximum_horizon_count <= kMaxOfiHorizons &&
         budget.minimum_sample_count != 0U &&
         budget.maximum_direct_p50_ns != 0U &&
         budget.maximum_direct_p99_ns >= budget.maximum_direct_p50_ns &&
         budget.maximum_pipeline_p50_ns != 0U &&
         budget.maximum_pipeline_p99_ns >= budget.maximum_pipeline_p50_ns &&
         budget.maximum_pipeline_p999_ns >= budget.maximum_pipeline_p99_ns &&
         budget.maximum_incremental_p50_ns != 0U;
}

OfiDeploymentResult
OfiDeploymentGate::evaluate(const MultiHorizonOfiPlan &plan,
                            const OfiDeploymentBudget &budget,
                            const OfiDeploymentEvidence &evidence) noexcept {
  OfiDeploymentResult result{};
  result.plan_generation = plan.generation();
  result.horizon_count = plan.valid() ? plan.config().horizon_count : 0U;
  if (!validBudget(budget)) {
    return result;
  }
  if (!plan.valid() || evidence.plan_generation == 0U ||
      evidence.horizon_count == 0U ||
      evidence.horizon_count > kMaxOfiHorizons || evidence.sample_count == 0U ||
      evidence.direct_p99_ns < evidence.direct_p50_ns ||
      evidence.pipeline_p99_ns < evidence.pipeline_p50_ns ||
      evidence.pipeline_p999_ns < evidence.pipeline_p99_ns) {
    result.status = OfiDeploymentStatus::InvalidEvidence;
    return result;
  }
  if (evidence.plan_generation != plan.generation()) {
    result.status = OfiDeploymentStatus::GenerationMismatch;
    return result;
  }
  if (evidence.horizon_count != plan.config().horizon_count) {
    result.status = OfiDeploymentStatus::HorizonCountMismatch;
    return result;
  }
  if (evidence.horizon_count > budget.maximum_horizon_count) {
    result.status = OfiDeploymentStatus::HorizonCountExceeded;
    return result;
  }
  if (evidence.sample_count < budget.minimum_sample_count) {
    result.status = OfiDeploymentStatus::InsufficientSamples;
    return result;
  }
  if (budget.require_owner_thread_affinity && !evidence.owner_thread_affinity) {
    result.status = OfiDeploymentStatus::AffinityRequired;
    return result;
  }
  if (budget.require_target_host_qualification &&
      !evidence.target_host_qualified) {
    result.status = OfiDeploymentStatus::TargetHostRequired;
    return result;
  }
  if (budget.require_sanitizer_qualification &&
      !evidence.sanitizers_qualified) {
    result.status = OfiDeploymentStatus::SanitizerQualificationRequired;
    return result;
  }
  if (evidence.direct_p50_ns > budget.maximum_direct_p50_ns) {
    result.status = OfiDeploymentStatus::DirectP50Exceeded;
    return result;
  }
  if (evidence.direct_p99_ns > budget.maximum_direct_p99_ns) {
    result.status = OfiDeploymentStatus::DirectP99Exceeded;
    return result;
  }
  if (evidence.pipeline_p50_ns > budget.maximum_pipeline_p50_ns) {
    result.status = OfiDeploymentStatus::PipelineP50Exceeded;
    return result;
  }
  if (evidence.pipeline_p99_ns > budget.maximum_pipeline_p99_ns) {
    result.status = OfiDeploymentStatus::PipelineP99Exceeded;
    return result;
  }
  if (evidence.pipeline_p999_ns > budget.maximum_pipeline_p999_ns) {
    result.status = OfiDeploymentStatus::PipelineP999Exceeded;
    return result;
  }
  if (evidence.incremental_p50_ns > budget.maximum_incremental_p50_ns) {
    result.status = OfiDeploymentStatus::IncrementalP50Exceeded;
    return result;
  }
  result.status = OfiDeploymentStatus::Accepted;
  return result;
}

} // namespace kinetic::features
