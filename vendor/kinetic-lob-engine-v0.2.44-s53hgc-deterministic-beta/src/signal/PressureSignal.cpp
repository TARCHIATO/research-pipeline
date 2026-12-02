#include "kinetic/signal/PressureSignal.h"

#include <algorithm>
#include <cmath>

namespace kinetic::signal {

PressureSignalPlan PressureSignalModel::buildPlan(
    const PressureSignalConfig &config, const std::uint64_t generation,
    const std::uint64_t expected_pressure_generation) noexcept {
  PressureSignalPlan plan{};
  plan.config_ = config;
  plan.generation_ = generation;
  plan.expected_pressure_generation_ = expected_pressure_generation;
  if (generation == 0U) {
    plan.status_ = PressureSignalPlanStatus::InvalidGeneration;
    return plan;
  }
  if (expected_pressure_generation == 0U) {
    plan.status_ = PressureSignalPlanStatus::InvalidPressureGeneration;
    return plan;
  }
  if (!std::isfinite(config.entry_threshold) ||
      !std::isfinite(config.exit_threshold) ||
      !std::isfinite(config.flip_threshold) ||
      !std::isfinite(config.score_gain) || config.entry_threshold <= 0.0 ||
      config.exit_threshold < 0.0 ||
      config.exit_threshold >= config.entry_threshold ||
      config.flip_threshold < config.entry_threshold ||
      config.score_gain <= 0.0) {
    return plan;
  }
  plan.reciprocal_entry_threshold_ = 1.0 / config.entry_threshold;
  plan.status_ = PressureSignalPlanStatus::Valid;
  return plan;
}

PressureSignalActivationResult
PressureSignalModel::activate(const PressureSignalPlan &plan) noexcept {
  PressureSignalActivationResult result{};
  result.previous_generation = activeGeneration();
  result.requested_generation = plan.generation();
  if (!plan.valid()) {
    return result;
  }
  if (has_active_plan_ && plan.generation() <= active_plan_.generation()) {
    result.status = PressureSignalActivationStatus::StaleGeneration;
    return result;
  }
  active_plan_ = plan;
  regime_ = PressureRegime::Neutral;
  last_sequence_ = 0U;
  has_active_plan_ = true;
  has_sequence_ = false;
  result.status = PressureSignalActivationStatus::Activated;
  return result;
}

PressureSignalResult
PressureSignalModel::observe(const PressureSignalInput &input) noexcept {
  PressureSignalResult result{};
  result.previous_regime = regime_;
  result.regime = regime_;
  result.kinetic_sequence = input.kinetic_sequence;
  result.pressure_generation = input.pressure.plan_generation;
  if (!has_active_plan_) {
    return result;
  }
  result.plan_generation = active_plan_.generation();
  if (!input.pressure.applied()) {
    result.status = PressureSignalStatus::InvalidProjection;
    return result;
  }
  if (!input.pressure_downstream_ready ||
      input.qualified_pressure_generation == 0U) {
    result.status = PressureSignalStatus::DownstreamNotReady;
    return result;
  }
  if (input.pressure.plan_generation !=
          active_plan_.expectedPressureGeneration() ||
      input.qualified_pressure_generation !=
          active_plan_.expectedPressureGeneration()) {
    result.status = PressureSignalStatus::PressureGenerationMismatch;
    return result;
  }
  if (input.resync_required) {
    result.status = PressureSignalStatus::ResyncRequired;
    return result;
  }
  if (input.kinetic_sequence == 0U) {
    result.status = PressureSignalStatus::InvalidSequence;
    return result;
  }
  if (has_sequence_ && input.kinetic_sequence <= last_sequence_) {
    result.status = PressureSignalStatus::SequenceRegression;
    return result;
  }

  const double pressure = input.pressure.pressure;
  const double score = std::tanh(active_plan_.config().score_gain * pressure);
  const double confidence = std::clamp(
      std::abs(pressure) * active_plan_.reciprocalEntryThreshold(), 0.0, 1.0);
  if (!std::isfinite(pressure) || !std::isfinite(score) ||
      !std::isfinite(confidence)) {
    result.status = PressureSignalStatus::NonFiniteOutput;
    return result;
  }

  result.regime = nextRegime(pressure);
  result.score = score;
  result.confidence = confidence;
  regime_ = result.regime;
  last_sequence_ = input.kinetic_sequence;
  has_sequence_ = true;
  result.status = PressureSignalStatus::Applied;
  return result;
}

void PressureSignalModel::reset() noexcept {
  active_plan_ = PressureSignalPlan{};
  resetState();
  has_active_plan_ = false;
}

void PressureSignalModel::resetState() noexcept {
  regime_ = PressureRegime::Neutral;
  last_sequence_ = 0U;
  has_sequence_ = false;
}

PressureRegime
PressureSignalModel::nextRegime(const double pressure) const noexcept {
  const PressureSignalConfig &config = active_plan_.config();
  switch (regime_) {
  case PressureRegime::Neutral:
    if (pressure >= config.entry_threshold) {
      return PressureRegime::BidDominant;
    }
    if (pressure <= -config.entry_threshold) {
      return PressureRegime::AskDominant;
    }
    return PressureRegime::Neutral;
  case PressureRegime::BidDominant:
    if (pressure <= -config.flip_threshold) {
      return PressureRegime::AskDominant;
    }
    return pressure > config.exit_threshold ? PressureRegime::BidDominant
                                            : PressureRegime::Neutral;
  case PressureRegime::AskDominant:
    if (pressure >= config.flip_threshold) {
      return PressureRegime::BidDominant;
    }
    return pressure < -config.exit_threshold ? PressureRegime::AskDominant
                                             : PressureRegime::Neutral;
  }
  return PressureRegime::Neutral;
}

} // namespace kinetic::signal
