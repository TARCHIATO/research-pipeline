#include "kinetic/features/DecayedOfi.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace kinetic::features {

DecayedOfiPlan
DecayedOfiAccumulator::buildPlan(const DecayedOfiConfig &config,
                                 const std::uint64_t generation) noexcept {
  DecayedOfiPlan plan{};
  plan.config_ = config;
  plan.generation_ = generation;
  if (config.half_life_ns == 0U || !(config.max_abs_ofi_lots > 0.0) ||
      !std::isfinite(config.max_abs_ofi_lots)) {
    return plan;
  }
  if (generation == 0U) {
    plan.status_ = DecayedOfiPlanStatus::InvalidGeneration;
    return plan;
  }
  plan.decay_per_ns_ =
      std::numbers::ln2 / static_cast<double>(config.half_life_ns);
  plan.status_ = DecayedOfiPlanStatus::Valid;
  return plan;
}

DecayedOfiActivationResult
DecayedOfiAccumulator::activate(const DecayedOfiPlan &plan,
                                const std::uint64_t now_ns) noexcept {
  DecayedOfiActivationResult result{};
  result.previous_generation = activeGeneration();
  result.requested_generation = plan.generation();
  if (!plan.valid()) {
    return result;
  }
  if (has_active_plan_ && plan.generation() <= active_plan_.generation()) {
    result.status = DecayedOfiActivationStatus::StaleGeneration;
    return result;
  }
  if (has_timestamp_ && now_ns < last_timestamp_ns_) {
    result.status = DecayedOfiActivationStatus::TimeRegression;
    return result;
  }
  active_plan_ = plan;
  value_ = 0.0;
  last_timestamp_ns_ = now_ns;
  has_active_plan_ = true;
  has_timestamp_ = true;
  result.status = DecayedOfiActivationStatus::Activated;
  return result;
}

DecayedOfiResult
DecayedOfiAccumulator::observe(const double signed_delta_lots,
                               const std::uint64_t now_ns) noexcept {
  if (!std::isfinite(signed_delta_lots)) {
    DecayedOfiResult result{};
    result.status = DecayedOfiStatus::NonFiniteDelta;
    result.previous_value = value_;
    result.current_value = value_;
    result.plan_generation = activeGeneration();
    return result;
  }
  return apply(signed_delta_lots, now_ns);
}

DecayedOfiResult
DecayedOfiAccumulator::advance(const std::uint64_t now_ns) noexcept {
  return apply(0.0, now_ns);
}

DecayedOfiResult
DecayedOfiAccumulator::apply(const double signed_delta_lots,
                             const std::uint64_t now_ns) noexcept {
  DecayedOfiResult result{};
  result.previous_value = value_;
  result.current_value = value_;
  result.plan_generation = activeGeneration();
  if (!has_active_plan_) {
    return result;
  }
  if (has_timestamp_ && now_ns < last_timestamp_ns_) {
    result.status = DecayedOfiStatus::TimeRegression;
    return result;
  }

  result.elapsed_ns = has_timestamp_ ? now_ns - last_timestamp_ns_ : 0U;
  const double exponent =
      -active_plan_.decay_per_ns_ * static_cast<double>(result.elapsed_ns);
  result.decay_factor = std::exp(exponent);
  const double candidate = value_ * result.decay_factor + signed_delta_lots;
  if (!std::isfinite(result.decay_factor) || !std::isfinite(candidate)) {
    result.status = DecayedOfiStatus::NonFiniteOutput;
    return result;
  }

  const double maximum = active_plan_.config().max_abs_ofi_lots;
  result.current_value = std::clamp(candidate, -maximum, maximum);
  result.clipped = result.current_value != candidate;
  value_ = result.current_value;
  last_timestamp_ns_ = now_ns;
  has_timestamp_ = true;
  result.status = DecayedOfiStatus::Applied;
  return result;
}

void DecayedOfiAccumulator::reset() noexcept {
  active_plan_ = {};
  value_ = 0.0;
  last_timestamp_ns_ = 0U;
  has_active_plan_ = false;
  has_timestamp_ = false;
}

} // namespace kinetic::features
