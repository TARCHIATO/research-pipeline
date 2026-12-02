#include "kinetic/features/MultiHorizonPressure.h"
#include "kinetic/pipeline/KineticPipeline.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>

namespace {

using Clock = std::chrono::steady_clock;
using Pipeline = kinetic::pipeline::KineticPipeline<64U>;
constexpr std::size_t kWarmup = 40U;
constexpr std::size_t kSamples = 1'000U;
constexpr std::size_t kBatchSize = 64U;

struct Distribution final {
  std::array<std::uint64_t, kSamples> samples{};

  void sort() noexcept { std::sort(samples.begin(), samples.end()); }

  [[nodiscard]] std::uint64_t quantile(const double fraction) const noexcept {
    return samples[static_cast<std::size_t>(
        fraction * static_cast<double>(kSamples - 1U))];
  }
};

template <typename Function>
std::uint64_t measurePerOperation(Function &&function) noexcept {
  const auto started = Clock::now();
  function();
  const auto elapsed = static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() -
                                                           started)
          .count());
  return elapsed / kBatchSize;
}

kinetic::features::FeatureSnapshot featureSnapshot() noexcept {
  kinetic::features::FeatureSnapshot snapshot{};
  snapshot.ofi_horizons = {100.0F, -500.0F, 2'000.0F, 0.0F};
  snapshot.ofi_plan_generation = 1U;
  snapshot.ofi_horizon_count = 3U;
  snapshot.ofi_mode = kinetic::features::OfiMode::StationaryMulti;
  snapshot.ofi_stationary = true;
  snapshot.valid = true;
  return snapshot;
}

kinetic::features::MultiHorizonOfiConfig ofiConfig() noexcept {
  kinetic::features::MultiHorizonOfiConfig config{};
  config.half_life_ns = {1'000'000U, 10'000'000U, 100'000'000U, 0U};
  config.horizon_count = 3U;
  return config;
}

kinetic::features::OfiDeploymentEvidence evidence() noexcept {
  kinetic::features::OfiDeploymentEvidence value{};
  value.plan_generation = 1U;
  value.horizon_count = 3U;
  value.sample_count = 20'000U;
  value.direct_p50_ns = 24U;
  value.direct_p99_ns = 30U;
  value.pipeline_p50_ns = 120U;
  value.pipeline_p99_ns = 180U;
  value.pipeline_p999_ns = 300U;
  value.incremental_p50_ns = 10U;
  value.owner_thread_affinity = true;
  value.target_host_qualified = true;
  value.sanitizers_qualified = true;
  return value;
}

Distribution benchmarkDirect(bool &valid, double &sink) noexcept {
  kinetic::features::MultiHorizonPressureConfig config{};
  const auto plan =
      kinetic::features::MultiHorizonPressureModel::buildPlan(config, 1U, 1U);
  auto features = featureSnapshot();
  valid = valid && plan.valid();
  std::uint64_t ordinal = 0U;
  const auto batch = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      ++ordinal;
      features.ofi_horizons[0] = ordinal % 2U == 0U ? 100.0F : 101.0F;
      const auto result =
          kinetic::features::MultiHorizonPressureModel::evaluate(features, plan,
                                                                 true, 1U);
      valid = valid && result.applied();
      sink += result.pressure;
    }
  };
  for (std::size_t warmup = 0U; warmup < kWarmup; ++warmup) {
    batch();
  }
  Distribution distribution{};
  for (std::size_t sample = 0U; sample < kSamples; ++sample) {
    distribution.samples[sample] = measurePerOperation(batch);
  }
  distribution.sort();
  return distribution;
}

Distribution benchmarkPipeline(bool &valid, double &sink) noexcept {
  kinetic::pde::PdeParameters parameters{};
  parameters.dx = 1.0F;
  Pipeline pipeline(parameters);
  const auto ofi_plan = Pipeline::buildMultiHorizonOfiPlan(ofiConfig(), 1U);
  kinetic::features::OfiDeploymentBudget budget{};
  valid = valid && pipeline
                       .activateQualifiedMultiHorizonOfiPlan(ofi_plan, budget,
                                                             evidence(), 1U)
                       .activated();
  kinetic::features::MultiHorizonPressureConfig pressure_config{};
  const auto pressure_plan =
      Pipeline::buildMultiHorizonPressurePlan(pressure_config, 1U, 1U);
  valid = valid &&
          pipeline.activateMultiHorizonPressurePlan(pressure_plan).activated();

  const auto batch = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      const auto result = pipeline.evaluateMultiHorizonPressure();
      valid = valid && result.applied();
      sink += result.projection.pressure;
    }
  };
  for (std::size_t warmup = 0U; warmup < kWarmup; ++warmup) {
    batch();
  }
  Distribution distribution{};
  for (std::size_t sample = 0U; sample < kSamples; ++sample) {
    distribution.samples[sample] = measurePerOperation(batch);
  }
  valid = valid && pipeline.pressureTelemetry().counters.evaluations_applied ==
                       (kWarmup + kSamples) * kBatchSize;
  distribution.sort();
  return distribution;
}

} // namespace

int main() {
  bool valid = true;
  double sink = 0.0;
  const Distribution direct = benchmarkDirect(valid, sink);
  const Distribution pipeline = benchmarkPipeline(valid, sink);
  std::cout << "multi_horizon_pressure_gate=" << (valid ? "pass" : "fail")
            << " batch_size=" << kBatchSize << " samples=" << kSamples
            << " direct_p50_ns=" << direct.quantile(0.50)
            << " direct_p99_ns=" << direct.quantile(0.99)
            << " direct_p999_ns=" << direct.quantile(0.999)
            << " pipeline_p50_ns=" << pipeline.quantile(0.50)
            << " pipeline_p99_ns=" << pipeline.quantile(0.99)
            << " pipeline_p999_ns=" << pipeline.quantile(0.999)
            << " ownership_p50_ns="
            << static_cast<std::int64_t>(pipeline.quantile(0.50)) -
                   static_cast<std::int64_t>(direct.quantile(0.50))
            << " sink=" << sink << '\n';
  return valid ? 0 : 1;
}
