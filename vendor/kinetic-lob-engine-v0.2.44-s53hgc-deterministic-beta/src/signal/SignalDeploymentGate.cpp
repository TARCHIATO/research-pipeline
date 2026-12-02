#include "kinetic/signal/SignalDeploymentGate.h"

namespace kinetic::signal {

bool SignalDeploymentGate::validBudget(
    const SignalDeploymentBudget &budget) noexcept {
  return budget.minimum_sample_count != 0U &&
         budget.maximum_direct_p50_ns != 0U &&
         budget.maximum_direct_p99_ns >= budget.maximum_direct_p50_ns &&
         budget.maximum_event_p50_ns != 0U &&
         budget.maximum_event_p99_ns >= budget.maximum_event_p50_ns &&
         budget.maximum_end_to_end_p50_ns != 0U &&
         budget.maximum_end_to_end_p99_ns >= budget.maximum_end_to_end_p50_ns &&
         budget.maximum_end_to_end_p999_ns >=
             budget.maximum_end_to_end_p99_ns &&
         budget.maximum_incremental_p50_ns != 0U;
}

SignalDeploymentResult SignalDeploymentGate::evaluate(
    const PressureSignalPlan &plan, const SignalDeploymentBudget &budget,
    const SignalDeploymentEvidence &evidence) noexcept {
  SignalDeploymentResult result{};
  result.signal_plan_generation = plan.generation();
  result.pressure_plan_generation = plan.expectedPressureGeneration();
  if (!validBudget(budget)) {
    return result;
  }
  if (!plan.valid() || evidence.signal_plan_generation == 0U ||
      evidence.pressure_plan_generation == 0U || evidence.sample_count == 0U ||
      evidence.direct_p99_ns < evidence.direct_p50_ns ||
      evidence.event_p99_ns < evidence.event_p50_ns ||
      evidence.end_to_end_p99_ns < evidence.end_to_end_p50_ns ||
      evidence.end_to_end_p999_ns < evidence.end_to_end_p99_ns) {
    result.status = SignalDeploymentStatus::InvalidEvidence;
    return result;
  }
  if (evidence.signal_plan_generation != plan.generation()) {
    result.status = SignalDeploymentStatus::SignalGenerationMismatch;
    return result;
  }
  if (evidence.pressure_plan_generation != plan.expectedPressureGeneration()) {
    result.status = SignalDeploymentStatus::PressureGenerationMismatch;
    return result;
  }
  if (evidence.sample_count < budget.minimum_sample_count) {
    result.status = SignalDeploymentStatus::InsufficientSamples;
    return result;
  }
  if (budget.require_owner_thread_affinity && !evidence.owner_thread_affinity) {
    result.status = SignalDeploymentStatus::AffinityRequired;
    return result;
  }
  if (budget.require_target_host_qualification &&
      !evidence.target_host_qualified) {
    result.status = SignalDeploymentStatus::TargetHostRequired;
    return result;
  }
  if (budget.require_sanitizer_qualification &&
      !evidence.sanitizers_qualified) {
    result.status = SignalDeploymentStatus::SanitizerQualificationRequired;
    return result;
  }
  if (evidence.direct_p50_ns > budget.maximum_direct_p50_ns) {
    result.status = SignalDeploymentStatus::DirectP50Exceeded;
    return result;
  }
  if (evidence.direct_p99_ns > budget.maximum_direct_p99_ns) {
    result.status = SignalDeploymentStatus::DirectP99Exceeded;
    return result;
  }
  if (evidence.event_p50_ns > budget.maximum_event_p50_ns) {
    result.status = SignalDeploymentStatus::EventP50Exceeded;
    return result;
  }
  if (evidence.event_p99_ns > budget.maximum_event_p99_ns) {
    result.status = SignalDeploymentStatus::EventP99Exceeded;
    return result;
  }
  if (evidence.end_to_end_p50_ns > budget.maximum_end_to_end_p50_ns) {
    result.status = SignalDeploymentStatus::EndToEndP50Exceeded;
    return result;
  }
  if (evidence.end_to_end_p99_ns > budget.maximum_end_to_end_p99_ns) {
    result.status = SignalDeploymentStatus::EndToEndP99Exceeded;
    return result;
  }
  if (evidence.end_to_end_p999_ns > budget.maximum_end_to_end_p999_ns) {
    result.status = SignalDeploymentStatus::EndToEndP999Exceeded;
    return result;
  }
  if (evidence.incremental_p50_ns > budget.maximum_incremental_p50_ns) {
    result.status = SignalDeploymentStatus::IncrementalP50Exceeded;
    return result;
  }
  result.status = SignalDeploymentStatus::Accepted;
  return result;
}

} // namespace kinetic::signal
