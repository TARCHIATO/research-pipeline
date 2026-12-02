#pragma once

#include "kinetic/signal/PressureSignal.h"

#include <cstdint>

namespace kinetic::signal {

struct SignalDeploymentBudget final {
  std::uint64_t minimum_sample_count{50'000U};
  std::uint64_t maximum_direct_p50_ns{75U};
  std::uint64_t maximum_direct_p99_ns{150U};
  std::uint64_t maximum_event_p50_ns{300U};
  std::uint64_t maximum_event_p99_ns{600U};
  std::uint64_t maximum_end_to_end_p50_ns{500U};
  std::uint64_t maximum_end_to_end_p99_ns{1'000U};
  std::uint64_t maximum_end_to_end_p999_ns{2'500U};
  std::uint64_t maximum_incremental_p50_ns{250U};
  bool require_owner_thread_affinity{true};
  bool require_target_host_qualification{true};
  bool require_sanitizer_qualification{true};
};

struct SignalDeploymentEvidence final {
  std::uint64_t signal_plan_generation{};
  std::uint64_t pressure_plan_generation{};
  std::uint64_t sample_count{};
  std::uint64_t direct_p50_ns{};
  std::uint64_t direct_p99_ns{};
  std::uint64_t event_p50_ns{};
  std::uint64_t event_p99_ns{};
  std::uint64_t end_to_end_p50_ns{};
  std::uint64_t end_to_end_p99_ns{};
  std::uint64_t end_to_end_p999_ns{};
  std::uint64_t incremental_p50_ns{};
  bool owner_thread_affinity{false};
  bool target_host_qualified{false};
  bool sanitizers_qualified{false};
};

enum class SignalDeploymentStatus : std::uint8_t {
  Accepted = 0,
  InvalidBudget = 1,
  InvalidEvidence = 2,
  SignalGenerationMismatch = 3,
  PressureGenerationMismatch = 4,
  InsufficientSamples = 5,
  AffinityRequired = 6,
  TargetHostRequired = 7,
  SanitizerQualificationRequired = 8,
  DirectP50Exceeded = 9,
  DirectP99Exceeded = 10,
  EventP50Exceeded = 11,
  EventP99Exceeded = 12,
  EndToEndP50Exceeded = 13,
  EndToEndP99Exceeded = 14,
  EndToEndP999Exceeded = 15,
  IncrementalP50Exceeded = 16,
};

struct SignalDeploymentResult final {
  SignalDeploymentStatus status{SignalDeploymentStatus::InvalidBudget};
  std::uint64_t signal_plan_generation{};
  std::uint64_t pressure_plan_generation{};

  [[nodiscard]] bool accepted() const noexcept {
    return status == SignalDeploymentStatus::Accepted;
  }
};

class SignalDeploymentGate final {
public:
  [[nodiscard]] static bool
  validBudget(const SignalDeploymentBudget &budget) noexcept;

  [[nodiscard]] static SignalDeploymentResult
  evaluate(const PressureSignalPlan &plan, const SignalDeploymentBudget &budget,
           const SignalDeploymentEvidence &evidence) noexcept;
};

} // namespace kinetic::signal
