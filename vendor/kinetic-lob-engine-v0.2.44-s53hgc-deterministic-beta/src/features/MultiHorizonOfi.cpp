#include "kinetic/features/MultiHorizonOfi.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace kinetic::features {

MultiHorizonOfiPlan
MultiHorizonOfiAccumulator::buildPlan(const MultiHorizonOfiConfig &config,
                                      const std::uint64_t generation) noexcept {
  MultiHorizonOfiPlan plan{};
  plan.config_ = config;
  plan.generation_ = generation;
  if (config.horizon_count == 0U || config.horizon_count > kMaxOfiHorizons ||
      !(config.max_abs_ofi_lots > 0.0) ||
      !std::isfinite(config.max_abs_ofi_lots)) {
    return plan;
  }
  for (std::size_t index = 0U; index < config.horizon_count; ++index) {
    const std::uint64_t half_life = config.half_life_ns[index];
    if (half_life == 0U ||
        (index != 0U && half_life <= config.half_life_ns[index - 1U])) {
      return plan;
    }
    plan.decay_per_ns_[index] =
        std::numbers::ln2 / static_cast<double>(half_life);
  }
  if (generation == 0U) {
    plan.status_ = MultiHorizonOfiPlanStatus::InvalidGeneration;
    return plan;
  }
  plan.status_ = MultiHorizonOfiPlanStatus::Valid;
  return plan;
}

MultiHorizonOfiActivationResult
MultiHorizonOfiAccumulator::activate(const MultiHorizonOfiPlan &plan,
                                     const std::uint64_t now_ns) noexcept {
  MultiHorizonOfiActivationResult result{};
  result.previous_generation = activeGeneration();
  result.requested_generation = plan.generation();
  if (!plan.valid()) {
    return result;
  }
  if (has_active_plan_ && plan.generation() <= active_plan_.generation()) {
    result.status = MultiHorizonOfiActivationStatus::StaleGeneration;
    return result;
  }
  if (!canAcceptTimestamp(now_ns)) {
    result.status = MultiHorizonOfiActivationStatus::TimeRegression;
    return result;
  }
  active_plan_ = plan;
  values_.fill(0.0);
  last_timestamp_ns_ = now_ns;
  has_active_plan_ = true;
  has_timestamp_ = true;
  result.status = MultiHorizonOfiActivationStatus::Activated;
  return result;
}

MultiHorizonOfiResult
MultiHorizonOfiAccumulator::observe(const double signed_delta_lots,
                                    const std::uint64_t now_ns) noexcept {
  if (!std::isfinite(signed_delta_lots)) {
    MultiHorizonOfiResult result{};
    result.status = MultiHorizonOfiStatus::NonFiniteDelta;
    result.values = values_;
    result.plan_generation = activeGeneration();
    return result;
  }
  return apply(signed_delta_lots, now_ns);
}

MultiHorizonOfiResult
MultiHorizonOfiAccumulator::advance(const std::uint64_t now_ns) noexcept {
  return apply(0.0, now_ns);
}

MultiHorizonOfiResult
MultiHorizonOfiAccumulator::apply(const double signed_delta_lots,
                                  const std::uint64_t now_ns) noexcept {
  MultiHorizonOfiResult result{};
  result.values = values_;
  result.decay_factors.fill(1.0);
  result.plan_generation = activeGeneration();
  if (!has_active_plan_) {
    return result;
  }
  if (!canAcceptTimestamp(now_ns)) {
    result.status = MultiHorizonOfiStatus::TimeRegression;
    return result;
  }

  result.elapsed_ns = has_timestamp_ ? now_ns - last_timestamp_ns_ : 0U;
  const double maximum = active_plan_.config().max_abs_ofi_lots;
  const std::size_t count = active_plan_.config().horizon_count;
  for (std::size_t index = 0U; index < count; ++index) {
    const double exponent = -active_plan_.decay_per_ns_[index] *
                            static_cast<double>(result.elapsed_ns);
    result.decay_factors[index] = std::exp(exponent);
    const double candidate =
        values_[index] * result.decay_factors[index] + signed_delta_lots;
    if (!std::isfinite(result.decay_factors[index]) ||
        !std::isfinite(candidate)) {
      result.status = MultiHorizonOfiStatus::NonFiniteOutput;
      result.values = values_;
      return result;
    }
    result.values[index] = std::clamp(candidate, -maximum, maximum);
    if (result.values[index] != candidate) {
      result.clipped_mask = static_cast<std::uint8_t>(
          result.clipped_mask | static_cast<std::uint8_t>(1U << index));
    }
  }

  values_ = result.values;
  last_timestamp_ns_ = now_ns;
  has_timestamp_ = true;
  result.status = MultiHorizonOfiStatus::Applied;
  return result;
}

void MultiHorizonOfiAccumulator::reset() noexcept {
  active_plan_ = {};
  values_.fill(0.0);
  last_timestamp_ns_ = 0U;
  has_active_plan_ = false;
  has_timestamp_ = false;
}

} // namespace kinetic::features
