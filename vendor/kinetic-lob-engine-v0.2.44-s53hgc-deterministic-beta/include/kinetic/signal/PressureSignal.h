#pragma once

#include "kinetic/features/MultiHorizonPressure.h"

#include <cstdint>

namespace kinetic::signal {

enum class PressureRegime : std::uint8_t {
  Neutral = 0,
  BidDominant = 1,
  AskDominant = 2,
};

struct PressureSignalConfig final {
  double entry_threshold{0.25};
  double exit_threshold{0.10};
  double flip_threshold{0.35};
  double score_gain{2.0};
};

enum class PressureSignalPlanStatus : std::uint8_t {
  Valid = 0,
  InvalidConfiguration = 1,
  InvalidGeneration = 2,
  InvalidPressureGeneration = 3,
};

class PressureSignalPlan final {
public:
  [[nodiscard]] bool valid() const noexcept {
    return status_ == PressureSignalPlanStatus::Valid;
  }
  [[nodiscard]] const PressureSignalConfig &config() const noexcept {
    return config_;
  }
  [[nodiscard]] std::uint64_t generation() const noexcept {
    return generation_;
  }
  [[nodiscard]] std::uint64_t expectedPressureGeneration() const noexcept {
    return expected_pressure_generation_;
  }
  [[nodiscard]] double reciprocalEntryThreshold() const noexcept {
    return reciprocal_entry_threshold_;
  }
  [[nodiscard]] PressureSignalPlanStatus status() const noexcept {
    return status_;
  }

private:
  friend class PressureSignalModel;

  PressureSignalConfig config_{};
  double reciprocal_entry_threshold_{};
  std::uint64_t generation_{};
  std::uint64_t expected_pressure_generation_{};
  PressureSignalPlanStatus status_{
      PressureSignalPlanStatus::InvalidConfiguration};
};

enum class PressureSignalActivationStatus : std::uint8_t {
  Activated = 0,
  InvalidPlan = 1,
  StaleGeneration = 2,
};

struct PressureSignalActivationResult final {
  PressureSignalActivationStatus status{
      PressureSignalActivationStatus::InvalidPlan};
  std::uint64_t previous_generation{};
  std::uint64_t requested_generation{};

  [[nodiscard]] bool activated() const noexcept {
    return status == PressureSignalActivationStatus::Activated;
  }
};

enum class PressureSignalStatus : std::uint8_t {
  Applied = 0,
  NoActivePlan = 1,
  InvalidProjection = 2,
  DownstreamNotReady = 3,
  PressureGenerationMismatch = 4,
  ResyncRequired = 5,
  InvalidSequence = 6,
  SequenceRegression = 7,
  NonFiniteOutput = 8,
};

struct PressureSignalInput final {
  features::MultiHorizonPressureResult pressure{};
  std::uint64_t qualified_pressure_generation{};
  std::uint64_t kinetic_sequence{};
  bool pressure_downstream_ready{false};
  bool resync_required{false};
};

struct PressureSignalResult final {
  PressureSignalStatus status{PressureSignalStatus::NoActivePlan};
  PressureRegime previous_regime{PressureRegime::Neutral};
  PressureRegime regime{PressureRegime::Neutral};
  double score{};
  double confidence{};
  std::uint64_t plan_generation{};
  std::uint64_t pressure_generation{};
  std::uint64_t kinetic_sequence{};

  [[nodiscard]] bool applied() const noexcept {
    return status == PressureSignalStatus::Applied;
  }
};

class PressureSignalModel final {
public:
  [[nodiscard]] static PressureSignalPlan
  buildPlan(const PressureSignalConfig &config, std::uint64_t generation,
            std::uint64_t expected_pressure_generation) noexcept;

  [[nodiscard]] PressureSignalActivationResult
  activate(const PressureSignalPlan &plan) noexcept;

  [[nodiscard]] PressureSignalResult
  observe(const PressureSignalInput &input) noexcept;

  [[nodiscard]] PressureRegime regime() const noexcept { return regime_; }
  [[nodiscard]] std::uint64_t activeGeneration() const noexcept {
    return has_active_plan_ ? active_plan_.generation() : 0U;
  }
  [[nodiscard]] std::uint64_t expectedPressureGeneration() const noexcept {
    return has_active_plan_ ? active_plan_.expectedPressureGeneration() : 0U;
  }
  [[nodiscard]] std::uint64_t lastSequence() const noexcept {
    return has_sequence_ ? last_sequence_ : 0U;
  }
  [[nodiscard]] bool hasActivePlan() const noexcept { return has_active_plan_; }

  void reset() noexcept;
  void resetState() noexcept;

private:
  [[nodiscard]] PressureRegime nextRegime(double pressure) const noexcept;

  PressureSignalPlan active_plan_{};
  PressureRegime regime_{PressureRegime::Neutral};
  std::uint64_t last_sequence_{};
  bool has_active_plan_{false};
  bool has_sequence_{false};
};

} // namespace kinetic::signal
