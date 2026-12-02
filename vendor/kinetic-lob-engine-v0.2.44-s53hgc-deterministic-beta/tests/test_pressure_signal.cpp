#include "kinetic/signal/PressureSignal.h"

#include <cassert>
#include <limits>

namespace {

kinetic::features::MultiHorizonPressureResult
pressure(const double value, const std::uint64_t generation = 7U) noexcept {
  kinetic::features::MultiHorizonPressureResult result{};
  result.status = kinetic::features::MultiHorizonPressureStatus::Applied;
  result.pressure = value;
  result.raw_pressure = value;
  result.plan_generation = generation;
  return result;
}

kinetic::signal::PressureSignalInput
input(const double value, const std::uint64_t sequence) noexcept {
  kinetic::signal::PressureSignalInput value_input{};
  value_input.pressure = pressure(value);
  value_input.qualified_pressure_generation = 7U;
  value_input.kinetic_sequence = sequence;
  value_input.pressure_downstream_ready = true;
  return value_input;
}

} // namespace

int main() {
  using kinetic::signal::PressureRegime;
  using kinetic::signal::PressureSignalActivationStatus;
  using kinetic::signal::PressureSignalConfig;
  using kinetic::signal::PressureSignalModel;
  using kinetic::signal::PressureSignalPlanStatus;
  using kinetic::signal::PressureSignalStatus;

  PressureSignalConfig config{};
  const auto plan = PressureSignalModel::buildPlan(config, 3U, 7U);
  assert(plan.valid());
  assert(PressureSignalModel::buildPlan(config, 0U, 7U).status() ==
         PressureSignalPlanStatus::InvalidGeneration);
  assert(PressureSignalModel::buildPlan(config, 3U, 0U).status() ==
         PressureSignalPlanStatus::InvalidPressureGeneration);
  auto invalid_config = config;
  invalid_config.exit_threshold = invalid_config.entry_threshold;
  assert(!PressureSignalModel::buildPlan(invalid_config, 3U, 7U).valid());
  invalid_config = config;
  invalid_config.flip_threshold = invalid_config.entry_threshold - 0.01;
  assert(!PressureSignalModel::buildPlan(invalid_config, 3U, 7U).valid());

  PressureSignalModel model{};
  assert(model.observe(input(0.5, 1U)).status ==
         PressureSignalStatus::NoActivePlan);
  assert(model.activate(plan).activated());
  assert(model.activate(plan).status ==
         PressureSignalActivationStatus::StaleGeneration);

  auto result = model.observe(input(0.30, 1U));
  assert(result.applied());
  assert(result.previous_regime == PressureRegime::Neutral);
  assert(result.regime == PressureRegime::BidDominant);
  assert(result.score > 0.0);
  assert(result.confidence == 1.0);

  result = model.observe(input(0.15, 2U));
  assert(result.regime == PressureRegime::BidDominant);
  result = model.observe(input(0.05, 3U));
  assert(result.regime == PressureRegime::Neutral);
  result = model.observe(input(-0.30, 4U));
  assert(result.regime == PressureRegime::AskDominant);
  result = model.observe(input(0.40, 5U));
  assert(result.regime == PressureRegime::BidDominant);

  auto rejected = input(0.10, 6U);
  rejected.pressure_downstream_ready = false;
  assert(model.observe(rejected).status ==
         PressureSignalStatus::DownstreamNotReady);
  rejected = input(0.10, 6U);
  rejected.qualified_pressure_generation = 8U;
  assert(model.observe(rejected).status ==
         PressureSignalStatus::PressureGenerationMismatch);
  rejected = input(0.10, 6U);
  rejected.resync_required = true;
  assert(model.observe(rejected).status ==
         PressureSignalStatus::ResyncRequired);
  rejected = input(0.10, 0U);
  assert(model.observe(rejected).status ==
         PressureSignalStatus::InvalidSequence);
  rejected = input(0.10, 5U);
  assert(model.observe(rejected).status ==
         PressureSignalStatus::SequenceRegression);
  rejected = input(std::numeric_limits<double>::infinity(), 6U);
  assert(model.observe(rejected).status ==
         PressureSignalStatus::NonFiniteOutput);
  assert(model.regime() == PressureRegime::BidDominant);
  assert(model.lastSequence() == 5U);
  model.resetState();
  assert(model.hasActivePlan());
  assert(model.regime() == PressureRegime::Neutral);
  assert(model.lastSequence() == 0U);

  const auto next_plan = PressureSignalModel::buildPlan(config, 4U, 8U);
  assert(model.activate(next_plan).activated());
  assert(model.regime() == PressureRegime::Neutral);
  assert(model.lastSequence() == 0U);
  return 0;
}
