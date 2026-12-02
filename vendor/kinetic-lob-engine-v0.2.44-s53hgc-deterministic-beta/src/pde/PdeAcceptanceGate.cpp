#include "kinetic/pde/PdeAcceptanceGate.h"

#include <algorithm>
#include <cmath>

namespace kinetic::pde {

bool PdeAcceptanceGate::validBudget(
    const PdeAcceptanceBudget &budget) noexcept {
  return budget.max_cfl_number > 0.0 && std::isfinite(budget.max_cfl_number) &&
         budget.max_truncation_mass >= 0.0 &&
         std::isfinite(budget.max_truncation_mass) &&
         budget.max_corrected_cells <= kWidth &&
         budget.absolute_mass_balance_tolerance >= 0.0 &&
         std::isfinite(budget.absolute_mass_balance_tolerance) &&
         budget.relative_mass_balance_tolerance >= 0.0 &&
         std::isfinite(budget.relative_mass_balance_tolerance) &&
         budget.relative_mass_floor > 0.0 &&
         std::isfinite(budget.relative_mass_floor);
}

PdeAcceptanceResult
PdeAcceptanceGate::evaluate(const StepResult &step,
                            const MassLedger<kWidth> &ledger,
                            const PdeAcceptanceBudget &budget) const noexcept {
  PdeAcceptanceResult result{};
  if (!validBudget(budget)) {
    return result;
  }
  if (step.status != StepStatus::Applied) {
    result.status = PdeAcceptanceStatus::StepRejected;
    return result;
  }

  const double balance_error = ledger.balanceError();
  const double balance_scale = std::max(budget.relative_mass_floor,
                                        std::fabs(ledger.initialMass()) +
                                            std::fabs(ledger.sourceMass()) +
                                            std::fabs(ledger.outgoingMass()) +
                                            std::fabs(ledger.truncationMass()));
  if (!std::isfinite(step.cfl_number) || !std::isfinite(step.truncation_mass) ||
      !std::isfinite(step.source_mass) || !std::isfinite(step.outgoing_mass) ||
      !std::isfinite(step.minimum_candidate_density) ||
      !std::isfinite(balance_error) || !std::isfinite(balance_scale) ||
      !std::isfinite(ledger.currentMass())) {
    result.status = PdeAcceptanceStatus::NonFiniteDiagnostics;
    return result;
  }

  result.absolute_mass_balance_error = std::fabs(balance_error);
  result.mass_balance_scale = balance_scale;
  result.allowed_mass_balance_error =
      budget.absolute_mass_balance_tolerance +
      budget.relative_mass_balance_tolerance * balance_scale;
  result.cfl_margin = budget.max_cfl_number - step.cfl_number;
  if (step.cfl_number > budget.max_cfl_number) {
    result.status = PdeAcceptanceStatus::CflBudgetExceeded;
    return result;
  }
  if (step.truncation_mass > budget.max_truncation_mass) {
    result.status = PdeAcceptanceStatus::TruncationBudgetExceeded;
    return result;
  }
  if (step.corrected_cells > budget.max_corrected_cells) {
    result.status = PdeAcceptanceStatus::CorrectionCellBudgetExceeded;
    return result;
  }
  if (result.absolute_mass_balance_error > result.allowed_mass_balance_error) {
    result.status = PdeAcceptanceStatus::MassBalanceBudgetExceeded;
    return result;
  }
  result.status = PdeAcceptanceStatus::Accepted;
  return result;
}

} // namespace kinetic::pde
