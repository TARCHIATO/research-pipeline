#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace kinetic::features {

inline constexpr std::size_t kMaxOfiHorizons = 4U;

struct MultiHorizonOfiConfig final {
  std::array<std::uint64_t, kMaxOfiHorizons> half_life_ns{
      1'000'000U, 10'000'000U, 100'000'000U, 0U};
  std::size_t horizon_count{3U};
  double max_abs_ofi_lots{1'000'000.0};
};

enum class MultiHorizonOfiPlanStatus : std::uint8_t {
  Valid = 0,
  InvalidConfiguration = 1,
  InvalidGeneration = 2,
};

class MultiHorizonOfiPlan final {
public:
  [[nodiscard]] bool valid() const noexcept {
    return status_ == MultiHorizonOfiPlanStatus::Valid;
  }
  [[nodiscard]] const MultiHorizonOfiConfig &config() const noexcept {
    return config_;
  }
  [[nodiscard]] std::uint64_t generation() const noexcept {
    return generation_;
  }
  [[nodiscard]] MultiHorizonOfiPlanStatus status() const noexcept {
    return status_;
  }

private:
  friend class MultiHorizonOfiAccumulator;

  MultiHorizonOfiConfig config_{};
  std::array<double, kMaxOfiHorizons> decay_per_ns_{};
  std::uint64_t generation_{};
  MultiHorizonOfiPlanStatus status_{
      MultiHorizonOfiPlanStatus::InvalidConfiguration};
};

enum class MultiHorizonOfiActivationStatus : std::uint8_t {
  Activated = 0,
  InvalidPlan = 1,
  StaleGeneration = 2,
  TimeRegression = 3,
};

struct MultiHorizonOfiActivationResult final {
  MultiHorizonOfiActivationStatus status{
      MultiHorizonOfiActivationStatus::InvalidPlan};
  std::uint64_t previous_generation{};
  std::uint64_t requested_generation{};

  [[nodiscard]] bool activated() const noexcept {
    return status == MultiHorizonOfiActivationStatus::Activated;
  }
};

enum class MultiHorizonOfiStatus : std::uint8_t {
  Applied = 0,
  NoActivePlan = 1,
  NonFiniteDelta = 2,
  TimeRegression = 3,
  NonFiniteOutput = 4,
};

struct MultiHorizonOfiResult final {
  MultiHorizonOfiStatus status{MultiHorizonOfiStatus::NoActivePlan};
  std::array<double, kMaxOfiHorizons> values{};
  std::array<double, kMaxOfiHorizons> decay_factors{};
  std::uint64_t elapsed_ns{};
  std::uint64_t plan_generation{};
  std::uint8_t clipped_mask{};

  [[nodiscard]] bool applied() const noexcept {
    return status == MultiHorizonOfiStatus::Applied;
  }
};

class MultiHorizonOfiAccumulator final {
public:
  [[nodiscard]] static MultiHorizonOfiPlan
  buildPlan(const MultiHorizonOfiConfig &config,
            std::uint64_t generation) noexcept;

  [[nodiscard]] MultiHorizonOfiActivationResult
  activate(const MultiHorizonOfiPlan &plan, std::uint64_t now_ns) noexcept;

  [[nodiscard]] MultiHorizonOfiResult observe(double signed_delta_lots,
                                              std::uint64_t now_ns) noexcept;

  [[nodiscard]] MultiHorizonOfiResult advance(std::uint64_t now_ns) noexcept;

  [[nodiscard]] const std::array<double, kMaxOfiHorizons> &
  values() const noexcept {
    return values_;
  }
  [[nodiscard]] std::size_t horizonCount() const noexcept {
    return has_active_plan_ ? active_plan_.config().horizon_count : 0U;
  }
  [[nodiscard]] std::uint64_t lastTimestampNs() const noexcept {
    return last_timestamp_ns_;
  }
  [[nodiscard]] std::uint64_t activeGeneration() const noexcept {
    return has_active_plan_ ? active_plan_.generation() : 0U;
  }
  [[nodiscard]] bool hasActivePlan() const noexcept { return has_active_plan_; }
  [[nodiscard]] const MultiHorizonOfiPlan &activePlan() const noexcept {
    return active_plan_;
  }
  [[nodiscard]] bool canAcceptTimestamp(std::uint64_t now_ns) const noexcept {
    return !has_timestamp_ || now_ns >= last_timestamp_ns_;
  }

  void reset() noexcept;

private:
  [[nodiscard]] MultiHorizonOfiResult apply(double signed_delta_lots,
                                            std::uint64_t now_ns) noexcept;

  MultiHorizonOfiPlan active_plan_{};
  std::array<double, kMaxOfiHorizons> values_{};
  std::uint64_t last_timestamp_ns_{};
  bool has_active_plan_{false};
  bool has_timestamp_{false};
};

} // namespace kinetic::features
