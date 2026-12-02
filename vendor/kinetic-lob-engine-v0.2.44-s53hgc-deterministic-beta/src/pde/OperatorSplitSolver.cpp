#include "kinetic/pde/OperatorSplitSolver.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace kinetic::pde {

bool OperatorSplitSolver::finite(const PdeState &state,
                                 const PdeForcing &forcing) const noexcept {
  for (std::size_t i = 0U; i < kWidth; ++i) {
    if (!std::isfinite(state.rho[i]) ||
        !std::isfinite(forcing.source_rate[i]) ||
        !std::isfinite(forcing.velocity[i])) {
      return false;
    }
  }
  return true;
}

double OperatorSplitSolver::cfl(const PdeForcing &forcing,
                                const double dt) const noexcept {
  float max_velocity = 0.0F;
  for (const float velocity : forcing.velocity) {
    max_velocity = std::max(max_velocity, std::fabs(velocity));
  }
  const double advection = static_cast<double>(max_velocity) * dt /
                           static_cast<double>(parameters_.dx);
  const double diffusion = 2.0 * static_cast<double>(parameters_.viscosity) *
                           dt /
                           (static_cast<double>(parameters_.dx) *
                            static_cast<double>(parameters_.dx));
  return advection + diffusion;
}

StepResult
OperatorSplitSolver::step(const PdeState &input, const PdeForcing &forcing,
                          const double dt, PdeState &output,
                          MassLedger<kWidth> &ledger) const noexcept {
  StepResult result{};
  if (!(parameters_.dx > 0.0F) || parameters_.viscosity < 0.0F ||
      parameters_.cfl_limit <= 0.0F ||
      parameters_.positivity_tolerance < 0.0F ||
      parameters_.truncation_mass_limit < 0.0 ||
      !std::isfinite(parameters_.truncation_mass_limit) || !(dt >= 0.0) ||
      !std::isfinite(dt)) {
    result.status = StepStatus::InvalidParameter;
    return result;
  }
  if (!finite(input, forcing)) {
    result.status = StepStatus::NonFiniteInput;
    return result;
  }
  result.cfl_number = cfl(forcing, dt);
  if (!std::isfinite(result.cfl_number) ||
      result.cfl_number > static_cast<double>(parameters_.cfl_limit)) {
    result.status = StepStatus::CflViolation;
    return result;
  }

  std::array<float, kWidth> work = input.rho;
  for (std::size_t i = 0U; i < kWidth; ++i) {
    const float source = forcing.source_rate[i] * static_cast<float>(dt);
    work[i] += source;
    if (!std::isfinite(work[i]) || !std::isfinite(source)) {
      result.status = StepStatus::NonFiniteOutput;
      return result;
    }
    result.source_mass +=
        static_cast<double>(source) * static_cast<double>(parameters_.dx);
  }

  std::array<float, kWidth> advected{};
  const float dt_over_dx = static_cast<float>(dt) / parameters_.dx;
  float left_boundary_flux = 0.0F;
  float right_boundary_flux = 0.0F;
  for (std::size_t i = 0U; i < kWidth; ++i) {
    const std::size_t left = i == 0U ? 0U : i - 1U;
    const std::size_t right = i + 1U == kWidth ? kWidth - 1U : i + 1U;
    const float left_velocity =
        0.5F * (forcing.velocity[left] + forcing.velocity[i]);
    const float right_velocity =
        0.5F * (forcing.velocity[i] + forcing.velocity[right]);
    const float left_flux = left_velocity >= 0.0F ? left_velocity * work[left]
                                                  : left_velocity * work[i];
    const float right_flux = right_velocity >= 0.0F
                                 ? right_velocity * work[i]
                                 : right_velocity * work[right];
    advected[i] = work[i] - dt_over_dx * (right_flux - left_flux);
    if (!std::isfinite(advected[i])) {
      result.status = StepStatus::NonFiniteOutput;
      return result;
    }
    if (i == 0U) {
      left_boundary_flux = left_flux;
    }
    if (i + 1U == kWidth) {
      right_boundary_flux = right_flux;
    }
  }
  result.outgoing_mass =
      dt * static_cast<double>(right_boundary_flux - left_boundary_flux);

  std::array<float, kWidth> diffused{};
  const float diffusion_factor =
      static_cast<float>(static_cast<double>(parameters_.viscosity) * dt /
                         (static_cast<double>(parameters_.dx) *
                          static_cast<double>(parameters_.dx)));
  for (std::size_t i = 0U; i < kWidth; ++i) {
    const std::size_t left = i == 0U ? 0U : i - 1U;
    const std::size_t right = i + 1U == kWidth ? kWidth - 1U : i + 1U;
    diffused[i] = advected[i] +
                  diffusion_factor *
                      (advected[left] - 2.0F * advected[i] + advected[right]);
    if (!std::isfinite(diffused[i])) {
      result.status = StepStatus::NonFiniteOutput;
      return result;
    }
  }

  result.minimum_candidate_density = std::numeric_limits<float>::max();
  for (float &value : diffused) {
    result.minimum_candidate_density =
        std::min(result.minimum_candidate_density, value);
    if (value < -parameters_.positivity_tolerance) {
      result.status = StepStatus::NegativeState;
      return result;
    }
    if (value < 0.0F) {
      result.truncation_mass +=
          static_cast<double>(-value) * static_cast<double>(parameters_.dx);
      ++result.corrected_cells;
      value = 0.0F;
    }
  }
  if (result.truncation_mass > parameters_.truncation_mass_limit) {
    result.status = StepStatus::TruncationBudgetExceeded;
    return result;
  }

  output.rho = diffused;
  ledger.recordSource(result.source_mass);
  ledger.recordOutgoing(result.outgoing_mass);
  ledger.recordTruncation(result.truncation_mass);
  ledger.updateCurrent(output.rho);
  result.status = StepStatus::Applied;
  return result;
}

} // namespace kinetic::pde
