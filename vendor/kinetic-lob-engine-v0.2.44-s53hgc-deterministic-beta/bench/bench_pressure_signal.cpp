#include "kinetic/pipeline/KineticPipeline.h"
#include "kinetic/signal/PressureSignal.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>

namespace {

using Clock = std::chrono::steady_clock;
using Pipeline = kinetic::pipeline::KineticPipeline<64U>;
constexpr std::size_t kWarmup = 30U;
constexpr std::size_t kSamples = 500U;
constexpr std::size_t kBatchSize = 32U;
constexpr std::uint64_t kTimestampStepNs = 100U;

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

kinetic::features::MultiHorizonOfiConfig ofiConfig() noexcept {
  kinetic::features::MultiHorizonOfiConfig config{};
  config.half_life_ns = {1'000'000U, 10'000'000U, 100'000'000U, 0U};
  config.horizon_count = 3U;
  return config;
}

kinetic::features::OfiDeploymentEvidence ofiEvidence() noexcept {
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

kinetic::features::PressureDeploymentEvidence pressureEvidence() noexcept {
  kinetic::features::PressureDeploymentEvidence value{};
  value.pressure_plan_generation = 10U;
  value.ofi_plan_generation = 1U;
  value.horizon_count = 3U;
  value.sample_count = 100'000U;
  value.direct_p50_ns = 15U;
  value.direct_p99_ns = 25U;
  value.direct_p999_ns = 40U;
  value.pipeline_p50_ns = 45U;
  value.pipeline_p99_ns = 75U;
  value.pipeline_p999_ns = 150U;
  value.ownership_p50_ns = 30U;
  value.owner_thread_affinity = true;
  value.target_host_qualified = true;
  value.sanitizers_qualified = true;
  return value;
}

bool configure(Pipeline &pipeline) noexcept {
  kinetic::features::OfiDeploymentBudget ofi_budget{};
  const auto ofi = Pipeline::buildMultiHorizonOfiPlan(ofiConfig(), 1U);
  if (!pipeline
           .activateQualifiedMultiHorizonOfiPlan(ofi, ofi_budget, ofiEvidence(),
                                                 1U)
           .activated()) {
    return false;
  }
  kinetic::features::MultiHorizonPressureConfig pressure_config{};
  const auto pressure =
      Pipeline::buildMultiHorizonPressurePlan(pressure_config, 10U, 1U);
  kinetic::features::PressureDeploymentBudget pressure_budget{};
  if (!pipeline
           .activateQualifiedMultiHorizonPressurePlan(pressure, pressure_budget,
                                                      pressureEvidence())
           .activated()) {
    return false;
  }
  kinetic::signal::PressureSignalConfig signal_config{};
  const auto signal =
      Pipeline::buildPressureSignalPlan(signal_config, 20U, 10U);
  return pipeline.activatePressureSignalPlan(signal).activated();
}

kinetic::contract::CanonicalRecord
alternatingRecord(const std::uint64_t sequence) noexcept {
  kinetic::contract::CanonicalRecord record{};
  record.kinetic_sequence = sequence;
  record.feed_sequence = sequence;
  record.instrument_id = 42U;
  record.event_type = sequence % 2U == 1U
                          ? kinetic::contract::EventType::Add
                          : kinetic::contract::EventType::Delete;
  record.side = kinetic::contract::Side::Bid;
  record.order_id = 1U;
  record.price_ticks = 0;
  record.size_lots = 100U;
  return record;
}

Distribution benchmarkDirect(bool &valid, double &sink) noexcept {
  kinetic::signal::PressureSignalConfig config{};
  const auto plan =
      kinetic::signal::PressureSignalModel::buildPlan(config, 20U, 10U);
  kinetic::signal::PressureSignalModel model{};
  valid = valid && model.activate(plan).activated();
  kinetic::signal::PressureSignalInput input{};
  input.pressure.status =
      kinetic::features::MultiHorizonPressureStatus::Applied;
  input.pressure.plan_generation = 10U;
  input.qualified_pressure_generation = 10U;
  input.pressure_downstream_ready = true;
  const auto batch = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      ++input.kinetic_sequence;
      input.pressure.pressure =
          input.kinetic_sequence % 2U == 0U ? -0.30 : 0.30;
      const auto result = model.observe(input);
      valid = valid && result.applied();
      sink += result.score;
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

Distribution benchmarkPipeline(const bool include_signal, bool &valid,
                               double &sink) noexcept {
  kinetic::pde::PdeParameters parameters{};
  parameters.dx = 1.0F;
  Pipeline pipeline(parameters);
  valid = valid && configure(pipeline);
  std::uint64_t sequence = 0U;
  std::uint64_t now_ns = 1U;
  const auto batch = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      ++sequence;
      now_ns += kTimestampStepNs;
      const auto process =
          pipeline.processEvent(7U, alternatingRecord(sequence), now_ns);
      valid =
          valid && process.status == kinetic::pipeline::ProcessStatus::Applied;
      if (include_signal) {
        const auto signal = pipeline.evaluatePressureSignal();
        valid = valid && signal.applied();
        sink += signal.signal.score;
      } else {
        sink += static_cast<double>(process.quantity_after);
      }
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

} // namespace

int main() {
  bool valid = true;
  double sink = 0.0;
  const Distribution direct = benchmarkDirect(valid, sink);
  const Distribution event_only = benchmarkPipeline(false, valid, sink);
  const Distribution end_to_end = benchmarkPipeline(true, valid, sink);
  std::cout << "pressure_signal_gate=" << (valid ? "pass" : "fail")
            << " batch_size=" << kBatchSize << " samples=" << kSamples
            << " direct_p50_ns=" << direct.quantile(0.50)
            << " direct_p99_ns=" << direct.quantile(0.99)
            << " event_p50_ns=" << event_only.quantile(0.50)
            << " event_p99_ns=" << event_only.quantile(0.99)
            << " end_to_end_p50_ns=" << end_to_end.quantile(0.50)
            << " end_to_end_p99_ns=" << end_to_end.quantile(0.99)
            << " end_to_end_p999_ns=" << end_to_end.quantile(0.999)
            << " inference_increment_p50_ns="
            << static_cast<std::int64_t>(end_to_end.quantile(0.50)) -
                   static_cast<std::int64_t>(event_only.quantile(0.50))
            << " sink=" << sink << '\n';
  return valid ? 0 : 1;
}
