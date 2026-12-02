#include "kinetic/signal/SignalDeploymentGate.h"

#include <cassert>

namespace {

kinetic::signal::PressureSignalPlan plan() noexcept {
  kinetic::signal::PressureSignalConfig config{};
  return kinetic::signal::PressureSignalModel::buildPlan(config, 20U, 10U);
}

kinetic::signal::SignalDeploymentEvidence evidence() noexcept {
  kinetic::signal::SignalDeploymentEvidence value{};
  value.signal_plan_generation = 20U;
  value.pressure_plan_generation = 10U;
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

} // namespace

int main() {
  using kinetic::signal::SignalDeploymentBudget;
  using kinetic::signal::SignalDeploymentGate;
  using kinetic::signal::SignalDeploymentStatus;

  const auto qualified_plan = plan();
  SignalDeploymentBudget budget{};
  auto proof = evidence();
  assert(SignalDeploymentGate::validBudget(budget));
  assert(
      SignalDeploymentGate::evaluate(qualified_plan, budget, proof).accepted());

  auto invalid_budget = budget;
  invalid_budget.maximum_end_to_end_p999_ns =
      invalid_budget.maximum_end_to_end_p99_ns - 1U;
  assert(!SignalDeploymentGate::validBudget(invalid_budget));
  assert(SignalDeploymentGate::evaluate(qualified_plan, invalid_budget, proof)
             .status == SignalDeploymentStatus::InvalidBudget);

  auto rejected = proof;
  rejected.end_to_end_p99_ns = rejected.end_to_end_p50_ns - 1U;
  assert(
      SignalDeploymentGate::evaluate(qualified_plan, budget, rejected).status ==
      SignalDeploymentStatus::InvalidEvidence);
  rejected = proof;
  rejected.signal_plan_generation = 21U;
  assert(
      SignalDeploymentGate::evaluate(qualified_plan, budget, rejected).status ==
      SignalDeploymentStatus::SignalGenerationMismatch);
  rejected = proof;
  rejected.pressure_plan_generation = 11U;
  assert(
      SignalDeploymentGate::evaluate(qualified_plan, budget, rejected).status ==
      SignalDeploymentStatus::PressureGenerationMismatch);
  rejected = proof;
  rejected.sample_count = budget.minimum_sample_count - 1U;
  assert(
      SignalDeploymentGate::evaluate(qualified_plan, budget, rejected).status ==
      SignalDeploymentStatus::InsufficientSamples);
  rejected = proof;
  rejected.owner_thread_affinity = false;
  assert(
      SignalDeploymentGate::evaluate(qualified_plan, budget, rejected).status ==
      SignalDeploymentStatus::AffinityRequired);
  rejected = proof;
  rejected.target_host_qualified = false;
  assert(
      SignalDeploymentGate::evaluate(qualified_plan, budget, rejected).status ==
      SignalDeploymentStatus::TargetHostRequired);
  rejected = proof;
  rejected.sanitizers_qualified = false;
  assert(
      SignalDeploymentGate::evaluate(qualified_plan, budget, rejected).status ==
      SignalDeploymentStatus::SanitizerQualificationRequired);

  rejected = proof;
  rejected.direct_p50_ns = budget.maximum_direct_p50_ns + 1U;
  rejected.direct_p99_ns = rejected.direct_p50_ns;
  assert(
      SignalDeploymentGate::evaluate(qualified_plan, budget, rejected).status ==
      SignalDeploymentStatus::DirectP50Exceeded);
  rejected = proof;
  rejected.direct_p99_ns = budget.maximum_direct_p99_ns + 1U;
  assert(
      SignalDeploymentGate::evaluate(qualified_plan, budget, rejected).status ==
      SignalDeploymentStatus::DirectP99Exceeded);
  rejected = proof;
  rejected.event_p50_ns = budget.maximum_event_p50_ns + 1U;
  rejected.event_p99_ns = rejected.event_p50_ns;
  assert(
      SignalDeploymentGate::evaluate(qualified_plan, budget, rejected).status ==
      SignalDeploymentStatus::EventP50Exceeded);
  rejected = proof;
  rejected.event_p99_ns = budget.maximum_event_p99_ns + 1U;
  assert(
      SignalDeploymentGate::evaluate(qualified_plan, budget, rejected).status ==
      SignalDeploymentStatus::EventP99Exceeded);
  rejected = proof;
  rejected.end_to_end_p50_ns = budget.maximum_end_to_end_p50_ns + 1U;
  rejected.end_to_end_p99_ns = rejected.end_to_end_p50_ns;
  rejected.end_to_end_p999_ns = rejected.end_to_end_p99_ns;
  assert(
      SignalDeploymentGate::evaluate(qualified_plan, budget, rejected).status ==
      SignalDeploymentStatus::EndToEndP50Exceeded);
  rejected = proof;
  rejected.end_to_end_p99_ns = budget.maximum_end_to_end_p99_ns + 1U;
  rejected.end_to_end_p999_ns = rejected.end_to_end_p99_ns;
  assert(
      SignalDeploymentGate::evaluate(qualified_plan, budget, rejected).status ==
      SignalDeploymentStatus::EndToEndP99Exceeded);
  rejected = proof;
  rejected.end_to_end_p999_ns = budget.maximum_end_to_end_p999_ns + 1U;
  assert(
      SignalDeploymentGate::evaluate(qualified_plan, budget, rejected).status ==
      SignalDeploymentStatus::EndToEndP999Exceeded);
  rejected = proof;
  rejected.incremental_p50_ns = budget.maximum_incremental_p50_ns + 1U;
  assert(
      SignalDeploymentGate::evaluate(qualified_plan, budget, rejected).status ==
      SignalDeploymentStatus::IncrementalP50Exceeded);
  return 0;
}
