#pragma once

#include <cstdint>

namespace kinetic::features {

struct DecayedOfiConfig final {
  std::uint64_t half_life_ns{1'000'000U};
  double max_abs_ofi_lots{1'000'000.0};
};

enum class DecayedOfiPlanStatus : std::uint8_t {
  Valid = 0,
  InvalidConfiguration = 1,
  InvalidGeneration = 2,
};

class DecayedOfiPlan final {
public:
  [[nodiscard]] bool valid() const noexcept {
    return status_ == DecayedOfiPlanStatus::Valid;
  }
  [[nodiscard]] const DecayedOfiConfig &config() const noexcept {
    return config_;
  }
  [[nodiscard]] std::uint64_t generation() const noexcept {
    return generation_;
  }
  [[nodiscard]] DecayedOfiPlanStatus status() const noexcept { return status_; }

private:
  friend class DecayedOfiAccumulator;

  DecayedOfiConfig config_{};
  double decay_per_ns_{};
  std::uint64_t generation_{};
  DecayedOfiPlanStatus status_{DecayedOfiPlanStatus::InvalidConfiguration};
};

enum class DecayedOfiActivationStatus : std::uint8_t {
  Activated = 0,
  InvalidPlan = 1,
  StaleGeneration = 2,
  TimeRegression = 3,
};

struct DecayedOfiActivationResult final {
  DecayedOfiActivationStatus status{DecayedOfiActivationStatus::InvalidPlan};
  std::uint64_t previous_generation{};
  std::uint64_t requested_generation{};

  [[nodiscard]] bool activated() const noexcept {
    return status == DecayedOfiActivationStatus::Activated;
  }
};

enum class DecayedOfiStatus : std::uint8_t {
  Applied = 0,
  NoActivePlan = 1,
  NonFiniteDelta = 2,
  TimeRegression = 3,
  NonFiniteOutput = 4,
};

struct DecayedOfiResult final {
  DecayedOfiStatus status{DecayedOfiStatus::NoActivePlan};
  double previous_value{};
  double current_value{};
  double decay_factor{1.0};
  std::uint64_t elapsed_ns{};
  std::uint64_t plan_generation{};
  bool clipped{false};

  [[nodiscard]] bool applied() const noexcept {
    return status == DecayedOfiStatus::Applied;
  }
};

class DecayedOfiAccumulator final {
public:
  [[nodiscard]] static DecayedOfiPlan
  buildPlan(const DecayedOfiConfig &config, std::uint64_t generation) noexcept;

  [[nodiscard]] DecayedOfiActivationResult
  activate(const DecayedOfiPlan &plan, std::uint64_t now_ns) noexcept;

  [[nodiscard]] DecayedOfiResult observe(double signed_delta_lots,
                                         std::uint64_t now_ns) noexcept;

  [[nodiscard]] DecayedOfiResult advance(std::uint64_t now_ns) noexcept;

  [[nodiscard]] double value() const noexcept { return value_; }
  [[nodiscard]] std::uint64_t lastTimestampNs() const noexcept {
    return last_timestamp_ns_;
  }
  [[nodiscard]] std::uint64_t activeGeneration() const noexcept {
    return has_active_plan_ ? active_plan_.generation() : 0U;
  }
  [[nodiscard]] bool hasActivePlan() const noexcept { return has_active_plan_; }
  [[nodiscard]] const DecayedOfiPlan &activePlan() const noexcept {
    return active_plan_;
  }

  void reset() noexcept;

private:
  [[nodiscard]] DecayedOfiResult apply(double signed_delta_lots,
                                       std::uint64_t now_ns) noexcept;

  DecayedOfiPlan active_plan_{};
  double value_{};
  std::uint64_t last_timestamp_ns_{};
  bool has_active_plan_{false};
  bool has_timestamp_{false};
};

} // namespace kinetic::features
