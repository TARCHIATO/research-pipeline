#include "kinetic/pde/OperatorSplitSolver.h"

#include <cassert>
#include <cmath>
#include <cstddef>
#include <limits>

int main() {
  kinetic::pde::PdeParameters parameters{};
  parameters.dx = 1.0F;
  parameters.viscosity = 0.1F;
  parameters.cfl_limit = 0.5F;
  kinetic::pde::OperatorSplitSolver solver(parameters);
  kinetic::pde::PdeState input{};
  input.rho[128U] = 10.0F;
  kinetic::pde::PdeForcing forcing{};
  forcing.source_rate[128U] = 2.0F;
  kinetic::pde::PdeState output{};
  kinetic::pde::MassLedger<kinetic::pde::kWidth> ledger{};
  ledger.begin(input.rho);

  auto result = solver.step(input, forcing, 0.1, output, ledger);
  assert(result.status == kinetic::pde::StepStatus::Applied);
  assert(result.cfl_number <= 0.5);
  assert(std::isfinite(output.rho[128U]));
  assert(ledger.sourceMass() > 0.19);
  assert(ledger.currentMass() > ledger.initialMass());
  assert(std::fabs(ledger.balanceError()) < 1.0e-5);

  forcing.velocity.fill(10.0F);
  result = solver.step(output, forcing, 0.1, output, ledger);
  assert(result.status == kinetic::pde::StepStatus::CflViolation);

  forcing.velocity.fill(0.0F);
  forcing.source_rate.fill(0.0F);
  input.rho.fill(0.0F);
  input.rho[0U] = -1.0F;
  output.rho.fill(7.0F);
  ledger.begin(input.rho);
  result = solver.step(input, forcing, 0.0, output, ledger);
  assert(result.status == kinetic::pde::StepStatus::NegativeState);
  assert(output.rho[0U] == 7.0F);

  input.rho[0U] = -5.0e-7F;
  ledger.begin(input.rho);
  result = solver.step(input, forcing, 0.0, output, ledger);
  assert(result.status == kinetic::pde::StepStatus::Applied);
  assert(output.rho[0U] == 0.0F);
  assert(result.corrected_cells == 1U);
  assert(result.truncation_mass > 4.9e-7 && result.truncation_mass < 5.1e-7);
  assert(std::fabs(ledger.balanceError()) < 1.0e-12);

  input.rho.fill(0.0F);
  for (std::size_t index = 0U; index < 32U; ++index) {
    input.rho[index] = -5.0e-7F;
  }
  output.rho.fill(8.0F);
  ledger.begin(input.rho);
  result = solver.step(input, forcing, 0.0, output, ledger);
  assert(result.status == kinetic::pde::StepStatus::TruncationBudgetExceeded);
  assert(output.rho[0U] == 8.0F);

  input.rho.fill(0.0F);
  forcing.source_rate.fill(std::numeric_limits<float>::max());
  output.rho.fill(9.0F);
  ledger.begin(input.rho);
  result = solver.step(input, forcing, 2.0, output, ledger);
  assert(result.status == kinetic::pde::StepStatus::NonFiniteOutput);
  assert(output.rho[0U] == 9.0F);

  kinetic::pde::MassLedger<kinetic::pde::kWidth> scaled_ledger{};
  input.rho.fill(1.0F);
  scaled_ledger.begin(input.rho, 0.5);
  assert(scaled_ledger.initialMass() == 128.0);
  return 0;
}
