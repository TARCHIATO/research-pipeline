#include "kinetic/pde/BoundedPdeStepper.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>

namespace {

using Clock = std::chrono::steady_clock;
constexpr std::size_t kWarmup = 20U;
constexpr std::size_t kSamples = 300U;

template <typename Function>
std::uint64_t measureNanoseconds(Function &&function) noexcept {
  const auto started = Clock::now();
  function();
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() -
                                                           started)
          .count());
}

std::uint64_t quantile(const std::array<std::uint64_t, kSamples> &sorted,
                       const double fraction) noexcept {
  return sorted[static_cast<std::size_t>(fraction *
                                         static_cast<double>(kSamples - 1U))];
}

} // namespace

int main() {
  kinetic::pde::PdeParameters parameters{};
  parameters.dx = 1.0F;
  parameters.viscosity = 0.05F;
  parameters.cfl_limit = 0.5F;
  kinetic::pde::OperatorSplitSolver solver(parameters);
  kinetic::pde::PdeForcingModel forcing_model{};
  kinetic::pde::PdeAcceptanceGate gate{};
  kinetic::pde::BoundedPdeStepper stepper{};

  kinetic::pde::PdeForcingConfig forcing_config{};
  forcing_config.dx_ticks = 1.0F;
  forcing_config.density_scale_lots_per_tick = 2.0F;
  forcing_config.ofi_scale_lots = 16.0F;
  forcing_config.imbalance_weight = 0.5F;
  forcing_config.ofi_weight = 0.5F;
  forcing_config.drift_gain_ticks_per_second = 4.0F;
  forcing_config.gradient_gain_ticks_per_second = 0.5F;
  forcing_config.max_abs_velocity_ticks_per_second = 4.0F;
  const auto plan =
      kinetic::pde::PdeForcingModel::buildExecutionPlan(forcing_config, 1U);
  kinetic::pde::PdeAcceptanceBudget budget{};
  budget.max_cfl_number = 0.4;
  kinetic::pde::PdeSubstepConfig substeps{};
  substeps.max_substeps = 8U;
  substeps.cfl_safety_factor = 1.0;

  kinetic::features::FeatureSnapshot features{};
  features.bid_depth = 75.0F;
  features.ask_depth = 25.0F;
  features.imbalance = 0.5F;
  features.ofi = 32.0F;
  features.valid = true;
  kinetic::pde::PdeState input{};
  for (std::size_t index = 0U; index < kinetic::pde::kWidth; ++index) {
    const std::size_t distance = index > 128U ? index - 128U : 128U - index;
    input.rho[index] =
        1.0F +
        static_cast<float>(32U - std::min(distance, std::size_t{32U})) * 0.125F;
  }

  bool valid = plan.valid();
  double sink = 0.0;
  kinetic::pde::PdeState output{};
  kinetic::pde::PdeForcing forcing{};
  kinetic::pde::MassLedger<kinetic::pde::kWidth> ledger{};
  for (std::size_t warmup = 0U; warmup < kWarmup; ++warmup) {
    const auto result =
        stepper.advance(solver, forcing_model, gate, plan, budget, substeps,
                        features, input, 0.05, output, forcing, ledger);
    valid = valid && result.applied() && result.required_substeps == 1U;
    sink += ledger.currentMass();
  }

  std::array<std::uint64_t, kSamples> direct_ns{};
  std::array<std::uint64_t, kSamples> bounded_one_ns{};
  std::array<std::uint64_t, kSamples> bounded_two_ns{};
  std::array<std::uint64_t, kSamples> bounded_four_ns{};
  std::array<std::uint64_t, kSamples> limit_rejection_ns{};
  for (std::size_t sample = 0U; sample < kSamples; ++sample) {
    direct_ns[sample] = measureNanoseconds([&] {
      kinetic::pde::PdeForcing local_forcing{};
      const auto forcing_result =
          forcing_model.build(input, features, plan, local_forcing);
      kinetic::pde::PdeState local_output{};
      kinetic::pde::MassLedger<kinetic::pde::kWidth> local_ledger{};
      local_ledger.begin(input.rho, 1.0);
      const auto step =
          solver.step(input, local_forcing, 0.05, local_output, local_ledger);
      const auto acceptance = gate.evaluate(step, local_ledger, budget);
      valid = valid && forcing_result.applied() && acceptance.accepted();
      sink += local_output.rho[128U];
    });
    bounded_one_ns[sample] = measureNanoseconds([&] {
      const auto result =
          stepper.advance(solver, forcing_model, gate, plan, budget, substeps,
                          features, input, 0.05, output, forcing, ledger);
      valid = valid && result.applied() && result.required_substeps == 1U;
      sink += output.rho[128U];
    });
    bounded_two_ns[sample] = measureNanoseconds([&] {
      const auto result =
          stepper.advance(solver, forcing_model, gate, plan, budget, substeps,
                          features, input, 0.15, output, forcing, ledger);
      valid = valid && result.applied() && result.required_substeps == 2U;
      sink += output.rho[128U];
    });
    bounded_four_ns[sample] = measureNanoseconds([&] {
      const auto result =
          stepper.advance(solver, forcing_model, gate, plan, budget, substeps,
                          features, input, 0.35, output, forcing, ledger);
      valid = valid && result.applied() && result.required_substeps == 4U;
      sink += output.rho[128U];
    });
    kinetic::pde::PdeSubstepConfig rejecting = substeps;
    rejecting.max_substeps = 2U;
    limit_rejection_ns[sample] = measureNanoseconds([&] {
      const auto result =
          stepper.advance(solver, forcing_model, gate, plan, budget, rejecting,
                          features, input, 0.35, output, forcing, ledger);
      valid =
          valid && result.status ==
                       kinetic::pde::BoundedPdeStepStatus::SubstepLimitExceeded;
      sink += static_cast<double>(result.required_substeps);
    });
  }

  std::sort(direct_ns.begin(), direct_ns.end());
  std::sort(bounded_one_ns.begin(), bounded_one_ns.end());
  std::sort(bounded_two_ns.begin(), bounded_two_ns.end());
  std::sort(bounded_four_ns.begin(), bounded_four_ns.end());
  std::sort(limit_rejection_ns.begin(), limit_rejection_ns.end());
  std::cout << "pde_runtime_gate=" << (valid ? "pass" : "fail")
            << " direct_p50_ns=" << quantile(direct_ns, 0.50)
            << " direct_p99_ns=" << quantile(direct_ns, 0.99)
            << " bounded_1_p50_ns=" << quantile(bounded_one_ns, 0.50)
            << " bounded_1_p99_ns=" << quantile(bounded_one_ns, 0.99)
            << " bounded_2_p50_ns=" << quantile(bounded_two_ns, 0.50)
            << " bounded_2_p99_ns=" << quantile(bounded_two_ns, 0.99)
            << " bounded_4_p50_ns=" << quantile(bounded_four_ns, 0.50)
            << " bounded_4_p99_ns=" << quantile(bounded_four_ns, 0.99)
            << " limit_reject_p50_ns=" << quantile(limit_rejection_ns, 0.50)
            << " limit_reject_p99_ns=" << quantile(limit_rejection_ns, 0.99)
            << " sink=" << sink << '\n';
  return valid ? 0 : 1;
}
