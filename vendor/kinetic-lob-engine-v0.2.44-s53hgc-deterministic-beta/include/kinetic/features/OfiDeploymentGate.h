#pragma once

#include "kinetic/features/MultiHorizonOfi.h"

#include <cstddef>
#include <cstdint>

namespace kinetic::features {

struct OfiDeploymentBudget final {
  std::size_t maximum_horizon_count{kMaxOfiHorizons};
  std::uint64_t minimum_sample_count{10'000U};
  std::uint64_t maximum_direct_p50_ns{50U};
  std::uint64_t maximum_direct_p99_ns{100U};
  std::uint64_t maximum_pipeline_p50_ns{250U};
  std::uint64_t maximum_pipeline_p99_ns{500U};
  std::uint64_t maximum_pipeline_p999_ns{1'000U};
  std::uint64_t maximum_incremental_p50_ns{50U};
  bool require_owner_thread_affinity{true};
  bool require_target_host_qualification{true};
  bool require_sanitizer_qualification{true};
};

struct OfiDeploymentEvidence final {
  std::uint64_t plan_generation{};
  std::size_t horizon_count{};
  std::uint64_t sample_count{};
  std::uint64_t direct_p50_ns{};
  std::uint64_t direct_p99_ns{};
  std::uint64_t pipeline_p50_ns{};
  std::uint64_t pipeline_p99_ns{};
  std::uint64_t pipeline_p999_ns{};
  std::uint64_t incremental_p50_ns{};
  bool owner_thread_affinity{false};
  bool target_host_qualified{false};
  bool sanitizers_qualified{false};
};

enum class OfiDeploymentStatus : std::uint8_t {
  Accepted = 0,
  InvalidBudget = 1,
  InvalidEvidence = 2,
  GenerationMismatch = 3,
  HorizonCountMismatch = 4,
  HorizonCountExceeded = 5,
  InsufficientSamples = 6,
  AffinityRequired = 7,
  TargetHostRequired = 8,
  SanitizerQualificationRequired = 9,
  DirectP50Exceeded = 10,
  DirectP99Exceeded = 11,
  PipelineP50Exceeded = 12,
  PipelineP99Exceeded = 13,
  PipelineP999Exceeded = 14,
  IncrementalP50Exceeded = 15,
};

struct OfiDeploymentResult final {
  OfiDeploymentStatus status{OfiDeploymentStatus::InvalidBudget};
  std::uint64_t plan_generation{};
  std::size_t horizon_count{};

  [[nodiscard]] bool accepted() const noexcept {
    return status == OfiDeploymentStatus::Accepted;
  }
};

class OfiDeploymentGate final {
public:
  [[nodiscard]] static bool
  validBudget(const OfiDeploymentBudget &budget) noexcept;

  [[nodiscard]] static OfiDeploymentResult
  evaluate(const MultiHorizonOfiPlan &plan, const OfiDeploymentBudget &budget,
           const OfiDeploymentEvidence &evidence) noexcept;
};

} // namespace kinetic::features
