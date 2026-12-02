#include "kinetic/pde/PdeAcceptanceGate.h"

#include <cassert>
#include <limits>

int main() {
  kinetic::pde::PdeState initial{};
  initial.rho.fill(1.0F);
  kinetic::pde::PdeState current = initial;
  current.rho[0U] = 2.0F;
  kinetic::pde::MassLedger<kinetic::pde::kWidth> ledger{};
  ledger.begin(initial.rho, 1.0);
  ledger.recordSource(1.0);
  ledger.updateCurrent(current.rho);

  kinetic::pde::StepResult step{};
  step.status = kinetic::pde::StepStatus::Applied;
  step.cfl_number = 0.25;
  step.source_mass = 1.0;
  step.minimum_candidate_density = 1.0F;
  kinetic::pde::PdeAcceptanceBudget budget{};
  kinetic::pde::PdeAcceptanceGate gate{};

  auto result = gate.evaluate(step, ledger, budget);
  assert(result.accepted());
  assert(result.absolute_mass_balance_error == 0.0);
  assert(result.cfl_margin == 0.25);

  budget.max_cfl_number = 0.2;
  result = gate.evaluate(step, ledger, budget);
  assert(result.status == kinetic::pde::PdeAcceptanceStatus::CflBudgetExceeded);

  budget.max_cfl_number = 0.5;
  step.truncation_mass = 2.0e-5;
  result = gate.evaluate(step, ledger, budget);
  assert(result.status ==
         kinetic::pde::PdeAcceptanceStatus::TruncationBudgetExceeded);

  step.truncation_mass = 0.0;
  step.corrected_cells = 2U;
  budget.max_corrected_cells = 1U;
  result = gate.evaluate(step, ledger, budget);
  assert(result.status ==
         kinetic::pde::PdeAcceptanceStatus::CorrectionCellBudgetExceeded);

  step.corrected_cells = 0U;
  budget.max_corrected_cells = kinetic::pde::kWidth;
  current.rho[0U] = 3.0F;
  ledger.updateCurrent(current.rho);
  result = gate.evaluate(step, ledger, budget);
  assert(result.status ==
         kinetic::pde::PdeAcceptanceStatus::MassBalanceBudgetExceeded);
  assert(result.absolute_mass_balance_error == 1.0);

  step.cfl_number = std::numeric_limits<double>::quiet_NaN();
  result = gate.evaluate(step, ledger, budget);
  assert(result.status ==
         kinetic::pde::PdeAcceptanceStatus::NonFiniteDiagnostics);

  step.status = kinetic::pde::StepStatus::CflViolation;
  result = gate.evaluate(step, ledger, budget);
  assert(result.status == kinetic::pde::PdeAcceptanceStatus::StepRejected);

  budget.relative_mass_floor = 0.0;
  result = gate.evaluate(step, ledger, budget);
  assert(result.status == kinetic::pde::PdeAcceptanceStatus::InvalidBudget);
  return 0;
}
