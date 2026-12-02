#include "kinetic/pde/BoundedPdeStepper.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace kinetic::pde {

bool BoundedPdeStepper::validConfig(const PdeSubstepConfig &config) noexcept {
  return config.max_substeps > 0U && config.cfl_safety_factor > 0.0 &&
         config.cfl_safety_factor <= 1.0 &&
         std::isfinite(config.cfl_safety_factor);
}

BoundedPdeStepResult BoundedPdeStepper::advance(
    const OperatorSplitSolver &solver, const PdeForcingModel &forcing_model,
    const PdeAcceptanceGate &acceptance_gate,
    const PdeForcingExecutionPlan &forcing_plan,
    const PdeAcceptanceBudget &acceptance_budget,
    const PdeSubstepConfig &substep_config,
    const features::FeatureSnapshot &features, const PdeState &input,
    const double dt, PdeState &output, PdeForcing &committed_forcing,
    MassLedger<kWidth> &committed_ledger) const noexcept {
  BoundedPdeStepResult result{};
  result.requested_dt = dt;
  if (!validConfig(substep_config) || !forcing_plan.valid() ||
      !PdeAcceptanceGate::validBudget(acceptance_budget)) {
    return result;
  }
  if (!(dt >= 0.0) || !std::isfinite(dt)) {
    result.status = BoundedPdeStepStatus::InvalidInput;
    return result;
  }

  const PdeParameters &parameters = solver.parameters();
  if (forcing_plan.config().dx_ticks != parameters.dx) {
    result.status = BoundedPdeStepStatus::IncompatibleGridSpacing;
    return result;
  }
  const double dx = static_cast<double>(parameters.dx);
  const double velocity_bound = static_cast<double>(
      forcing_plan.config().max_abs_velocity_ticks_per_second);
  const double advection_bound = velocity_bound * dt / dx;
  const double diffusion_bound =
      2.0 * static_cast<double>(parameters.viscosity) * dt / (dx * dx);
  result.conservative_cfl_bound = advection_bound + diffusion_bound;
  result.cfl_threshold = std::min(static_cast<double>(parameters.cfl_limit),
                                  acceptance_budget.max_cfl_number) *
                         substep_config.cfl_safety_factor;
  if (!(dx > 0.0) || !std::isfinite(result.conservative_cfl_bound) ||
      !(result.cfl_threshold > 0.0) || !std::isfinite(result.cfl_threshold)) {
    result.status = BoundedPdeStepStatus::InvalidConfiguration;
    return result;
  }

  const double required = std::max(
      1.0, std::ceil(result.conservative_cfl_bound / result.cfl_threshold));
  if (required > static_cast<double>(substep_config.max_substeps) ||
      required >
          static_cast<double>(std::numeric_limits<std::uint32_t>::max())) {
    result.status = BoundedPdeStepStatus::SubstepLimitExceeded;
    result.required_substeps =
        required >
                static_cast<double>(std::numeric_limits<std::uint32_t>::max())
            ? std::numeric_limits<std::uint32_t>::max()
            : static_cast<std::uint32_t>(required);
    return result;
  }
  result.required_substeps = static_cast<std::uint32_t>(required);
  result.substep_dt = dt / static_cast<double>(result.required_substeps);

  PdeState candidate_state = input;
  PdeForcing candidate_forcing{};
  StepResult aggregate_step{};
  aggregate_step.status = StepStatus::Applied;
  aggregate_step.minimum_candidate_density = std::numeric_limits<float>::max();
  MassLedger<kWidth> aggregate_ledger{};
  aggregate_ledger.begin(input.rho, dx);

  for (std::uint32_t substep = 0U; substep < result.required_substeps;
       ++substep) {
    result.forcing = forcing_model.build(candidate_state, features,
                                         forcing_plan, candidate_forcing);
    if (!result.forcing.applied()) {
      result.status = BoundedPdeStepStatus::ForcingRejected;
      return result;
    }

    PdeState next_state{};
    MassLedger<kWidth> substep_ledger{};
    substep_ledger.begin(candidate_state.rho, dx);
    result.step = solver.step(candidate_state, candidate_forcing,
                              result.substep_dt, next_state, substep_ledger);
    if (result.step.status != StepStatus::Applied) {
      result.status = BoundedPdeStepStatus::SolverRejected;
      return result;
    }
    result.acceptance = acceptance_gate.evaluate(result.step, substep_ledger,
                                                 acceptance_budget);
    if (!result.acceptance.accepted()) {
      result.status = BoundedPdeStepStatus::SubstepAcceptanceRejected;
      return result;
    }

    aggregate_step.cfl_number =
        std::max(aggregate_step.cfl_number, result.step.cfl_number);
    aggregate_step.truncation_mass += result.step.truncation_mass;
    aggregate_step.source_mass += result.step.source_mass;
    aggregate_step.outgoing_mass += result.step.outgoing_mass;
    aggregate_step.minimum_candidate_density =
        std::min(aggregate_step.minimum_candidate_density,
                 result.step.minimum_candidate_density);
    const std::uint32_t remaining = std::numeric_limits<std::uint32_t>::max() -
                                    aggregate_step.corrected_cells;
    aggregate_step.corrected_cells +=
        std::min(remaining, result.step.corrected_cells);
    candidate_state = next_state;
    ++result.completed_substeps;
  }

  aggregate_ledger.recordSource(aggregate_step.source_mass);
  aggregate_ledger.recordOutgoing(aggregate_step.outgoing_mass);
  aggregate_ledger.recordTruncation(aggregate_step.truncation_mass);
  aggregate_ledger.updateCurrent(candidate_state.rho);
  result.step = aggregate_step;
  result.acceptance = acceptance_gate.evaluate(aggregate_step, aggregate_ledger,
                                               acceptance_budget);
  if (!result.acceptance.accepted()) {
    result.status = BoundedPdeStepStatus::AggregateAcceptanceRejected;
    return result;
  }

  output = candidate_state;
  committed_forcing = candidate_forcing;
  committed_ledger = aggregate_ledger;
  result.status = BoundedPdeStepStatus::Applied;
  return result;
}

} // namespace kinetic::pde
