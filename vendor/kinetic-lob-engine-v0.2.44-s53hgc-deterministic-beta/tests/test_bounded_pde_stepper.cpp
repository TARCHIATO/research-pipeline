#include "kinetic/pde/BoundedPdeStepper.h"

#include <cassert>
#include <cmath>

int main() {
  kinetic::pde::PdeParameters parameters{};
  parameters.dx = 1.0F;
  parameters.viscosity = 0.0F;
  parameters.cfl_limit = 0.5F;
  kinetic::pde::OperatorSplitSolver solver(parameters);
  kinetic::pde::PdeForcingModel forcing_model{};
  kinetic::pde::PdeAcceptanceGate gate{};
  kinetic::pde::BoundedPdeStepper stepper{};

  kinetic::pde::PdeForcingConfig forcing_config{};
  forcing_config.dx_ticks = 1.0F;
  forcing_config.drift_gain_ticks_per_second = 4.0F;
  forcing_config.max_abs_velocity_ticks_per_second = 4.0F;
  const auto plan =
      kinetic::pde::PdeForcingModel::buildExecutionPlan(forcing_config, 3U);
  kinetic::pde::PdeAcceptanceBudget budget{};
  budget.max_cfl_number = 0.4;
  kinetic::pde::PdeSubstepConfig substeps{};
  substeps.max_substeps = 4U;
  substeps.cfl_safety_factor = 1.0;

  kinetic::features::FeatureSnapshot features{};
  features.bid_depth = 2.0F;
  features.imbalance = 1.0F;
  features.valid = true;
  kinetic::pde::PdeState input{};
  input.rho.fill(1.0F);
  kinetic::pde::PdeState output{};
  output.rho.fill(9.0F);
  kinetic::pde::PdeForcing forcing{};
  forcing.velocity.fill(9.0F);
  kinetic::pde::MassLedger<kinetic::pde::kWidth> ledger{};

  auto result =
      stepper.advance(solver, forcing_model, gate, plan, budget, substeps,
                      features, input, 0.3, output, forcing, ledger);
  assert(result.applied());
  assert(result.required_substeps == 3U);
  assert(result.completed_substeps == 3U);
  assert(std::fabs(result.substep_dt - 0.1) < 1.0e-15);
  assert(result.step.cfl_number <= 0.4);
  assert(result.acceptance.accepted());
  assert(forcing.velocity.front() == 4.0F);
  assert(ledger.initialMass() == 256.0);
  assert(ledger.currentMass() == 256.0);

  const auto committed_output = output.rho;
  const auto committed_forcing = forcing.velocity;
  substeps.max_substeps = 2U;
  result = stepper.advance(solver, forcing_model, gate, plan, budget, substeps,
                           features, input, 0.3, output, forcing, ledger);
  assert(result.status ==
         kinetic::pde::BoundedPdeStepStatus::SubstepLimitExceeded);
  assert(result.required_substeps == 3U);
  assert(result.completed_substeps == 0U);
  assert(output.rho == committed_output);
  assert(forcing.velocity == committed_forcing);

  kinetic::pde::PdeForcingConfig destructive_config{};
  destructive_config.dx_ticks = 1.0F;
  destructive_config.relaxation_rate_per_second = 20.0F;
  destructive_config.max_abs_source_rate_lots_per_tick_per_second = 20.0F;
  const auto destructive_plan =
      kinetic::pde::PdeForcingModel::buildExecutionPlan(destructive_config, 4U);
  substeps.max_substeps = 4U;
  result =
      stepper.advance(solver, forcing_model, gate, destructive_plan, budget,
                      substeps, features, input, 0.2, output, forcing, ledger);
  assert(result.status == kinetic::pde::BoundedPdeStepStatus::SolverRejected);
  assert(result.step.status == kinetic::pde::StepStatus::NegativeState);
  assert(output.rho == committed_output);

  features.valid = false;
  result = stepper.advance(solver, forcing_model, gate, plan, budget, substeps,
                           features, input, 0.1, output, forcing, ledger);
  assert(result.status == kinetic::pde::BoundedPdeStepStatus::ForcingRejected);
  assert(output.rho == committed_output);
  return 0;
}
