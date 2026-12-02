#include "kinetic/features/PressureDeploymentGate.h"

namespace kinetic::features {

bool PressureDeploymentGate::validBudget(
    const PressureDeploymentBudget &budget) noexcept {
  return budget.maximum_horizon_count != 0U &&
         budget.maximum_horizon_count <= kMaxOfiHorizons &&
         budget.minimum_sample_count != 0U &&
         budget.maximum_direct_p50_ns != 0U &&
         budget.maximum_direct_p99_ns >= budget.maximum_direct_p50_ns &&
         budget.maximum_direct_p999_ns >= budget.maximum_direct_p99_ns &&
         budget.maximum_pipeline_p50_ns != 0U &&
         budget.maximum_pipeline_p99_ns >= budget.maximum_pipeline_p50_ns &&
         budget.maximum_pipeline_p999_ns >= budget.maximum_pipeline_p99_ns &&
         budget.maximum_ownership_p50_ns != 0U;
}

PressureDeploymentResult PressureDeploymentGate::evaluate(
    const MultiHorizonPressurePlan &plan,
    const PressureDeploymentBudget &budget,
    const PressureDeploymentEvidence &evidence) noexcept {
  PressureDeploymentResult result{};
  result.pressure_plan_generation = plan.generation();
  result.ofi_plan_generation = plan.expectedOfiGeneration();
  result.horizon_count = plan.valid() ? plan.config().horizon_count : 0U;
  if (!validBudget(budget)) {
    return result;
  }
  if (!plan.valid() || evidence.pressure_plan_generation == 0U ||
      evidence.ofi_plan_generation == 0U || evidence.horizon_count == 0U ||
      evidence.horizon_count > kMaxOfiHorizons || evidence.sample_count == 0U ||
      evidence.direct_p99_ns < evidence.direct_p50_ns ||
      evidence.direct_p999_ns < evidence.direct_p99_ns ||
      evidence.pipeline_p99_ns < evidence.pipeline_p50_ns ||
      evidence.pipeline_p999_ns < evidence.pipeline_p99_ns) {
    result.status = PressureDeploymentStatus::InvalidEvidence;
    return result;
  }
  if (evidence.pressure_plan_generation != plan.generation()) {
    result.status = PressureDeploymentStatus::PressureGenerationMismatch;
    return result;
  }
  if (evidence.ofi_plan_generation != plan.expectedOfiGeneration()) {
    result.status = PressureDeploymentStatus::OfiGenerationMismatch;
    return result;
  }
  if (evidence.horizon_count != plan.config().horizon_count) {
    result.status = PressureDeploymentStatus::HorizonCountMismatch;
    return result;
  }
  if (evidence.horizon_count > budget.maximum_horizon_count) {
    result.status = PressureDeploymentStatus::HorizonCountExceeded;
    return result;
  }
  if (evidence.sample_count < budget.minimum_sample_count) {
    result.status = PressureDeploymentStatus::InsufficientSamples;
    return result;
  }
  if (budget.require_owner_thread_affinity && !evidence.owner_thread_affinity) {
    result.status = PressureDeploymentStatus::AffinityRequired;
    return result;
  }
  if (budget.require_target_host_qualification &&
      !evidence.target_host_qualified) {
    result.status = PressureDeploymentStatus::TargetHostRequired;
    return result;
  }
  if (budget.require_sanitizer_qualification &&
      !evidence.sanitizers_qualified) {
    result.status = PressureDeploymentStatus::SanitizerQualificationRequired;
    return result;
  }
  if (evidence.direct_p50_ns > budget.maximum_direct_p50_ns) {
    result.status = PressureDeploymentStatus::DirectP50Exceeded;
    return result;
  }
  if (evidence.direct_p99_ns > budget.maximum_direct_p99_ns) {
    result.status = PressureDeploymentStatus::DirectP99Exceeded;
    return result;
  }
  if (evidence.direct_p999_ns > budget.maximum_direct_p999_ns) {
    result.status = PressureDeploymentStatus::DirectP999Exceeded;
    return result;
  }
  if (evidence.pipeline_p50_ns > budget.maximum_pipeline_p50_ns) {
    result.status = PressureDeploymentStatus::PipelineP50Exceeded;
    return result;
  }
  if (evidence.pipeline_p99_ns > budget.maximum_pipeline_p99_ns) {
    result.status = PressureDeploymentStatus::PipelineP99Exceeded;
    return result;
  }
  if (evidence.pipeline_p999_ns > budget.maximum_pipeline_p999_ns) {
    result.status = PressureDeploymentStatus::PipelineP999Exceeded;
    return result;
  }
  if (evidence.ownership_p50_ns > budget.maximum_ownership_p50_ns) {
    result.status = PressureDeploymentStatus::OwnershipP50Exceeded;
    return result;
  }
  result.status = PressureDeploymentStatus::Accepted;
  return result;
}

} // namespace kinetic::features
