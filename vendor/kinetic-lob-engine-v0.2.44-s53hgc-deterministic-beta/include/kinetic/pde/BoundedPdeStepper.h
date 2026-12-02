#pragma once

#include "kinetic/pde/OperatorSplitSolver.h"
#include "kinetic/pde/PdeAcceptanceGate.h"
#include "kinetic/pde/PdeForcingModel.h"

#include <cstdint>

namespace kinetic::pde {

struct PdeSubstepConfig final {
  std::uint32_t max_substeps{8U};
  double cfl_safety_factor{0.9};
};

enum class BoundedPdeStepStatus : std::uint8_t {
  Applied = 0,
  InvalidConfiguration = 1,
  InvalidInput = 2,
  IncompatibleGridSpacing = 3,
  SubstepLimitExceeded = 4,
  ForcingRejected = 5,
  SolverRejected = 6,
  SubstepAcceptanceRejected = 7,
  AggregateAcceptanceRejected = 8,
  ResyncRequired = 9,
  NoActivePlan = 10,
};

struct BoundedPdeStepResult final {
  BoundedPdeStepStatus status{BoundedPdeStepStatus::InvalidConfiguration};
  PdeForcingResult forcing{};
  StepResult step{};
  PdeAcceptanceResult acceptance{};
  double requested_dt{};
  double substep_dt{};
  double conservative_cfl_bound{};
  double cfl_threshold{};
  std::uint32_t required_substeps{};
  std::uint32_t completed_substeps{};

  [[nodiscard]] bool applied() const noexcept {
    return status == BoundedPdeStepStatus::Applied;
  }
};

class BoundedPdeStepper final {
public:
  [[nodiscard]] static bool
  validConfig(const PdeSubstepConfig &config) noexcept;

  // All outputs preserve their previous values unless every substep and the
  // aggregate acceptance gate succeed.
  [[nodiscard]] BoundedPdeStepResult
  advance(const OperatorSplitSolver &solver,
          const PdeForcingModel &forcing_model,
          const PdeAcceptanceGate &acceptance_gate,
          const PdeForcingExecutionPlan &forcing_plan,
          const PdeAcceptanceBudget &acceptance_budget,
          const PdeSubstepConfig &substep_config,
          const features::FeatureSnapshot &features, const PdeState &input,
          double dt, PdeState &output, PdeForcing &committed_forcing,
          MassLedger<kWidth> &committed_ledger) const noexcept;
};

} // namespace kinetic::pde
