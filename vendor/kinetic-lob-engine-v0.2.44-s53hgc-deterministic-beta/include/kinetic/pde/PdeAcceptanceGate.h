#pragma once

#include "kinetic/pde/OperatorSplitSolver.h"

#include <cstdint>

namespace kinetic::pde {

struct PdeAcceptanceBudget final {
  double max_cfl_number{0.5};
  double max_truncation_mass{1.0e-5};
  std::uint32_t max_corrected_cells{kWidth};
  double absolute_mass_balance_tolerance{1.0e-4};
  double relative_mass_balance_tolerance{1.0e-6};
  double relative_mass_floor{1.0};
};

enum class PdeAcceptanceStatus : std::uint8_t {
  Accepted = 0,
  InvalidBudget = 1,
  StepRejected = 2,
  NonFiniteDiagnostics = 3,
  CflBudgetExceeded = 4,
  TruncationBudgetExceeded = 5,
  CorrectionCellBudgetExceeded = 6,
  MassBalanceBudgetExceeded = 7,
};

struct PdeAcceptanceResult final {
  PdeAcceptanceStatus status{PdeAcceptanceStatus::InvalidBudget};
  double absolute_mass_balance_error{};
  double mass_balance_scale{};
  double allowed_mass_balance_error{};
  double cfl_margin{};

  [[nodiscard]] bool accepted() const noexcept {
    return status == PdeAcceptanceStatus::Accepted;
  }
};

class PdeAcceptanceGate final {
public:
  [[nodiscard]] static bool
  validBudget(const PdeAcceptanceBudget &budget) noexcept;

  [[nodiscard]] PdeAcceptanceResult
  evaluate(const StepResult &step, const MassLedger<kWidth> &ledger,
           const PdeAcceptanceBudget &budget) const noexcept;
};

} // namespace kinetic::pde
