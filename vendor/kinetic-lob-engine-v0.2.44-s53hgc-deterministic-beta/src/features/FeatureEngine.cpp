#include "kinetic/features/FeatureEngine.h"

#include <algorithm>
#include <cmath>

namespace kinetic::features {

void FeatureEngine::reset() noexcept {
  bid_depth_ = 0.0;
  ask_depth_ = 0.0;
  ofi_ = 0.0;
  decayed_ofi_.reset();
  multi_horizon_ofi_.reset();
  valid_ = true;
}

void FeatureEngine::applyDepth(const contract::CanonicalRecord &record,
                               const shadow::ApplyResult &result) noexcept {
  const double delta = static_cast<double>(result.quantity_after) -
                       static_cast<double>(result.quantity_before);
  if (record.side == contract::Side::Bid) {
    bid_depth_ = std::max(0.0, bid_depth_ + delta);
  } else if (record.side == contract::Side::Ask) {
    ask_depth_ = std::max(0.0, ask_depth_ + delta);
  } else {
    valid_ = false;
  }
}

void FeatureEngine::onApplied(const contract::CanonicalRecord &record,
                              const shadow::ApplyResult &result,
                              const bool visible_in_grid) noexcept {
  if (!visible_in_grid || record.side == contract::Side::Undefined) {
    return;
  }

  const double delta = static_cast<double>(result.quantity_after) -
                       static_cast<double>(result.quantity_before);
  applyDepth(record, result);
  if (record.side == contract::Side::Bid) {
    ofi_ += delta;
  } else if (record.side == contract::Side::Ask) {
    ofi_ -= delta;
  }
}

bool FeatureEngine::onApplied(const contract::CanonicalRecord &record,
                              const shadow::ApplyResult &result,
                              const bool visible_in_grid,
                              const std::uint64_t now_ns) noexcept {
  if (!decayed_ofi_.hasActivePlan() && !multi_horizon_ofi_.hasActivePlan()) {
    onApplied(record, result, visible_in_grid);
    return true;
  }

  if (!visible_in_grid || record.side == contract::Side::Undefined) {
    return multi_horizon_ofi_.hasActivePlan()
               ? multi_horizon_ofi_.advance(now_ns).applied()
               : decayed_ofi_.advance(now_ns).applied();
  }
  const double delta = static_cast<double>(result.quantity_after) -
                       static_cast<double>(result.quantity_before);
  const double signed_delta =
      record.side == contract::Side::Bid ? delta : -delta;
  const bool ofi_applied =
      multi_horizon_ofi_.hasActivePlan()
          ? multi_horizon_ofi_.observe(signed_delta, now_ns).applied()
          : decayed_ofi_.observe(signed_delta, now_ns).applied();
  if (!ofi_applied) {
    return false;
  }
  applyDepth(record, result);
  return valid_;
}

bool FeatureEngine::seedDepth(const contract::CanonicalRecord &record,
                              const shadow::ApplyResult &result,
                              const bool visible_in_grid) noexcept {
  if (!visible_in_grid) {
    return true;
  }
  if (result.status != shadow::ApplyStatus::Applied ||
      record.side == contract::Side::Undefined) {
    return false;
  }
  applyDepth(record, result);
  return valid_;
}

DecayedOfiActivationResult
FeatureEngine::activateOfiDecayPlan(const DecayedOfiPlan &plan,
                                    const std::uint64_t now_ns) noexcept {
  if (multi_horizon_ofi_.hasActivePlan()) {
    DecayedOfiActivationResult result{};
    result.previous_generation = multi_horizon_ofi_.activeGeneration();
    result.requested_generation = plan.generation();
    if (!plan.valid()) {
      return result;
    }
    if (plan.generation() <= result.previous_generation) {
      result.status = DecayedOfiActivationStatus::StaleGeneration;
      return result;
    }
    if (!multi_horizon_ofi_.canAcceptTimestamp(now_ns)) {
      result.status = DecayedOfiActivationStatus::TimeRegression;
      return result;
    }
    DecayedOfiAccumulator candidate{};
    result = candidate.activate(plan, now_ns);
    if (result.activated()) {
      result.previous_generation = multi_horizon_ofi_.activeGeneration();
      decayed_ofi_ = candidate;
      multi_horizon_ofi_.reset();
    }
    return result;
  }
  return decayed_ofi_.activate(plan, now_ns);
}

MultiHorizonOfiActivationResult FeatureEngine::activateMultiHorizonOfiPlan(
    const MultiHorizonOfiPlan &plan, const std::uint64_t now_ns) noexcept {
  if (decayed_ofi_.hasActivePlan()) {
    MultiHorizonOfiActivationResult result{};
    result.previous_generation = decayed_ofi_.activeGeneration();
    result.requested_generation = plan.generation();
    if (!plan.valid()) {
      return result;
    }
    if (plan.generation() <= result.previous_generation) {
      result.status = MultiHorizonOfiActivationStatus::StaleGeneration;
      return result;
    }
    if (now_ns < decayed_ofi_.lastTimestampNs()) {
      result.status = MultiHorizonOfiActivationStatus::TimeRegression;
      return result;
    }
    MultiHorizonOfiAccumulator candidate{};
    result = candidate.activate(plan, now_ns);
    if (result.activated()) {
      result.previous_generation = decayed_ofi_.activeGeneration();
      multi_horizon_ofi_ = candidate;
      decayed_ofi_.reset();
    }
    return result;
  }
  return multi_horizon_ofi_.activate(plan, now_ns);
}

OfiMode FeatureEngine::ofiMode() const noexcept {
  if (multi_horizon_ofi_.hasActivePlan()) {
    return OfiMode::StationaryMulti;
  }
  return decayed_ofi_.hasActivePlan() ? OfiMode::StationarySingle
                                      : OfiMode::Cumulative;
}

bool FeatureEngine::canAcceptTimestamp(
    const std::uint64_t now_ns) const noexcept {
  if (multi_horizon_ofi_.hasActivePlan()) {
    return multi_horizon_ofi_.canAcceptTimestamp(now_ns);
  }
  return !decayed_ofi_.hasActivePlan() ||
         now_ns >= decayed_ofi_.lastTimestampNs();
}

bool FeatureEngine::resetState(const std::uint64_t now_ns) noexcept {
  DecayedOfiPlan plan{};
  MultiHorizonOfiPlan multi_plan{};
  const OfiMode mode = ofiMode();
  if (mode != OfiMode::Cumulative) {
    if (!canAcceptTimestamp(now_ns)) {
      return false;
    }
    if (mode == OfiMode::StationaryMulti) {
      multi_plan = multi_horizon_ofi_.activePlan();
    } else {
      plan = decayed_ofi_.activePlan();
    }
  }
  bid_depth_ = 0.0;
  ask_depth_ = 0.0;
  ofi_ = 0.0;
  decayed_ofi_.reset();
  multi_horizon_ofi_.reset();
  valid_ = true;
  if (mode == OfiMode::StationaryMulti) {
    return multi_horizon_ofi_.activate(multi_plan, now_ns).activated();
  }
  return mode == OfiMode::Cumulative ||
         decayed_ofi_.activate(plan, now_ns).activated();
}

FeatureSnapshot FeatureEngine::makeSnapshot() const noexcept {
  const double total = bid_depth_ + ask_depth_;
  const double imbalance =
      total > 0.0 ? (bid_depth_ - ask_depth_) / total : 0.0;
  FeatureSnapshot result{};
  result.bid_depth = static_cast<float>(bid_depth_);
  result.ask_depth = static_cast<float>(ask_depth_);
  result.imbalance = static_cast<float>(imbalance);
  result.ofi_mode = ofiMode();
  if (result.ofi_mode == OfiMode::StationaryMulti) {
    result.ofi_horizon_count =
        static_cast<std::uint8_t>(multi_horizon_ofi_.horizonCount());
    const auto &values = multi_horizon_ofi_.values();
    for (std::size_t index = 0U; index < multi_horizon_ofi_.horizonCount();
         ++index) {
      result.ofi_horizons[index] = static_cast<float>(values[index]);
    }
    result.ofi = result.ofi_horizons[0U];
    result.ofi_plan_generation = multi_horizon_ofi_.activeGeneration();
    result.ofi_timestamp_ns = multi_horizon_ofi_.lastTimestampNs();
  } else {
    const double value = result.ofi_mode == OfiMode::StationarySingle
                             ? decayed_ofi_.value()
                             : ofi_;
    result.ofi = static_cast<float>(value);
    result.ofi_horizons[0U] = result.ofi;
    result.ofi_plan_generation = decayed_ofi_.activeGeneration();
    result.ofi_timestamp_ns = decayed_ofi_.lastTimestampNs();
  }
  result.ofi_stationary = result.ofi_mode != OfiMode::Cumulative;
  result.valid = valid_ && std::isfinite(result.bid_depth) &&
                 std::isfinite(result.ask_depth) &&
                 std::isfinite(result.imbalance) && std::isfinite(result.ofi);
  for (std::size_t index = 0U; index < result.ofi_horizon_count; ++index) {
    result.valid = result.valid && std::isfinite(result.ofi_horizons[index]);
  }
  return result;
}

FeatureSnapshot FeatureEngine::snapshot() const noexcept {
  return makeSnapshot();
}

FeatureSnapshot FeatureEngine::snapshot(const std::uint64_t now_ns) noexcept {
  if (ofiMode() == OfiMode::Cumulative) {
    return snapshot();
  }
  const bool applied = multi_horizon_ofi_.hasActivePlan()
                           ? multi_horizon_ofi_.advance(now_ns).applied()
                           : decayed_ofi_.advance(now_ns).applied();
  FeatureSnapshot value = makeSnapshot();
  value.valid = value.valid && applied;
  return value;
}

} // namespace kinetic::features
