#pragma once

#include "kinetic/contract/CanonicalRecord.h"
#include "kinetic/features/DecayedOfi.h"
#include "kinetic/features/MultiHorizonOfi.h"
#include "kinetic/shadow/ShadowOrderBook.h"

#include <array>
#include <cstdint>

namespace kinetic::features {

enum class OfiMode : std::uint8_t {
  Cumulative = 0,
  StationarySingle = 1,
  StationaryMulti = 2,
};

struct FeatureSnapshot final {
  float bid_depth{};
  float ask_depth{};
  float imbalance{};
  float ofi{};
  std::array<float, kMaxOfiHorizons> ofi_horizons{};
  std::uint64_t ofi_plan_generation{};
  std::uint64_t ofi_timestamp_ns{};
  std::uint8_t ofi_horizon_count{1U};
  OfiMode ofi_mode{OfiMode::Cumulative};
  bool ofi_stationary{false};
  bool valid{false};
};

class FeatureEngine final {
public:
  void reset() noexcept;

  void onApplied(const contract::CanonicalRecord &record,
                 const shadow::ApplyResult &result,
                 bool visible_in_grid) noexcept;

  [[nodiscard]] bool onApplied(const contract::CanonicalRecord &record,
                               const shadow::ApplyResult &result,
                               bool visible_in_grid,
                               std::uint64_t now_ns) noexcept;

  // Snapshot inventory seeds standing depth but is not order flow.
  [[nodiscard]] bool seedDepth(const contract::CanonicalRecord &record,
                               const shadow::ApplyResult &result,
                               bool visible_in_grid) noexcept;

  [[nodiscard]] DecayedOfiActivationResult
  activateOfiDecayPlan(const DecayedOfiPlan &plan,
                       std::uint64_t now_ns) noexcept;

  [[nodiscard]] MultiHorizonOfiActivationResult
  activateMultiHorizonOfiPlan(const MultiHorizonOfiPlan &plan,
                              std::uint64_t now_ns) noexcept;

  [[nodiscard]] bool canAcceptTimestamp(std::uint64_t now_ns) const noexcept;
  [[nodiscard]] bool resetState(std::uint64_t now_ns) noexcept;

  [[nodiscard]] FeatureSnapshot snapshot() const noexcept;
  [[nodiscard]] FeatureSnapshot snapshot(std::uint64_t now_ns) noexcept;
  [[nodiscard]] std::uint64_t activeOfiPlanGeneration() const noexcept {
    return multi_horizon_ofi_.hasActivePlan()
               ? multi_horizon_ofi_.activeGeneration()
               : decayed_ofi_.activeGeneration();
  }
  [[nodiscard]] OfiMode ofiMode() const noexcept;

private:
  void applyDepth(const contract::CanonicalRecord &record,
                  const shadow::ApplyResult &result) noexcept;
  [[nodiscard]] FeatureSnapshot makeSnapshot() const noexcept;

  double bid_depth_{0.0};
  double ask_depth_{0.0};
  double ofi_{0.0};
  DecayedOfiAccumulator decayed_ofi_{};
  MultiHorizonOfiAccumulator multi_horizon_ofi_{};
  bool valid_{true};
};

} // namespace kinetic::features
