#pragma once

#include "kinetic/features/MultiHorizonPressure.h"

#include <cstddef>
#include <cstdint>

namespace kinetic::features {

struct PressureDeploymentBudget final {
  std::size_t maximum_horizon_count{kMaxOfiHorizons};
  std::uint64_t minimum_sample_count{50'000U};
  std::uint64_t maximum_direct_p50_ns{30U};
  std::uint64_t maximum_direct_p99_ns{100U};
  std::uint64_t maximum_direct_p999_ns{250U};
  std::uint64_t maximum_pipeline_p50_ns{100U};
  std::uint64_t maximum_pipeline_p99_ns{250U};
  std::uint64_t maximum_pipeline_p999_ns{1'000U};
  std::uint64_t maximum_ownership_p50_ns{75U};
  bool require_owner_thread_affinity{true};
  bool require_target_host_qualification{true};
  bool require_sanitizer_qualification{true};
};

struct PressureDeploymentEvidence final {
  std::uint64_t pressure_plan_generation{};
  std::uint64_t ofi_plan_generation{};
  std::size_t horizon_count{};
  std::uint64_t sample_count{};
  std::uint64_t direct_p50_ns{};
  std::uint64_t direct_p99_ns{};
  std::uint64_t direct_p999_ns{};
  std::uint64_t pipeline_p50_ns{};
  std::uint64_t pipeline_p99_ns{};
  std::uint64_t pipeline_p999_ns{};
  std::uint64_t ownership_p50_ns{};
  bool owner_thread_affinity{false};
  bool target_host_qualified{false};
  bool sanitizers_qualified{false};
};

enum class PressureDeploymentStatus : std::uint8_t {
  Accepted = 0,
  InvalidBudget = 1,
  InvalidEvidence = 2,
  PressureGenerationMismatch = 3,
  OfiGenerationMismatch = 4,
  HorizonCountMismatch = 5,
  HorizonCountExceeded = 6,
  InsufficientSamples = 7,
  AffinityRequired = 8,
  TargetHostRequired = 9,
  SanitizerQualificationRequired = 10,
  DirectP50Exceeded = 11,
  DirectP99Exceeded = 12,
  DirectP999Exceeded = 13,
  PipelineP50Exceeded = 14,
  PipelineP99Exceeded = 15,
  PipelineP999Exceeded = 16,
  OwnershipP50Exceeded = 17,
};

struct PressureDeploymentResult final {
  PressureDeploymentStatus status{PressureDeploymentStatus::InvalidBudget};
  std::uint64_t pressure_plan_generation{};
  std::uint64_t ofi_plan_generation{};
  std::size_t horizon_count{};

  [[nodiscard]] bool accepted() const noexcept {
    return status == PressureDeploymentStatus::Accepted;
  }
};

class PressureDeploymentGate final {
public:
  [[nodiscard]] static bool
  validBudget(const PressureDeploymentBudget &budget) noexcept;

  [[nodiscard]] static PressureDeploymentResult
  evaluate(const MultiHorizonPressurePlan &plan,
           const PressureDeploymentBudget &budget,
           const PressureDeploymentEvidence &evidence) noexcept;
};

} // namespace kinetic::features
