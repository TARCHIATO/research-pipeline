#pragma once

#include "kinetic/pde/MassLedger.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace kinetic::pde {

inline constexpr std::size_t kWidth = 256U;

/** Density samples on the fixed spatial grid; density units must match forcing and dx. */
struct PdeState final {
  std::array<float, kWidth> rho{};
};

/** Per-cell source rates and transport velocities for one proposed evolution step. */
struct PdeForcing final {
  std::array<float, kWidth> source_rate{};
  std::array<float, kWidth> velocity{};
};

/** Spatial, diffusion, CFL and non-negativity admission tolerances. */
struct PdeParameters final {
  float dx{1.0F};
  float viscosity{0.0F};
  float cfl_limit{0.5F};
  float positivity_tolerance{1.0e-6F};
  double truncation_mass_limit{1.0e-5};
};

enum class StepStatus : std::uint8_t {
  Applied = 0,
  InvalidParameter = 1,
  CflViolation = 2,
  NonFiniteInput = 3,
  NonFiniteOutput = 4,
  NegativeState = 5,
  TruncationBudgetExceeded = 6,
};

struct StepResult final {
  StepStatus status{StepStatus::InvalidParameter};
  double cfl_number{0.0};
  double truncation_mass{0.0};
  double source_mass{0.0};
  double outgoing_mass{0.0};
  float minimum_candidate_density{0.0F};
  std::uint32_t corrected_cells{0U};
};

/** Bounded-grid operator splitting with explicit numerical admission and mass accounting. */
class OperatorSplitSolver final {
public:
  explicit OperatorSplitSolver(PdeParameters parameters) noexcept
      : parameters_(parameters) {}

  /** Propose a step of duration dt; report rejection explicitly and account for numerical mass changes. */
  [[nodiscard]] StepResult step(const PdeState &input,
                                const PdeForcing &forcing, double dt,
                                PdeState &output,
                                MassLedger<kWidth> &ledger) const noexcept;

  [[nodiscard]] const PdeParameters &parameters() const noexcept {
    return parameters_;
  }

private:
  [[nodiscard]] bool finite(const PdeState &state,
                            const PdeForcing &forcing) const noexcept;
  [[nodiscard]] double cfl(const PdeForcing &forcing, double dt) const noexcept;

  PdeParameters parameters_{};
};

} // namespace kinetic::pde
