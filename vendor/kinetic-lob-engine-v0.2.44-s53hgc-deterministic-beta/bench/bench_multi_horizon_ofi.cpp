#include "kinetic/features/MultiHorizonOfi.h"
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
constexpr std::size_t kWarmup = 20U;
constexpr std::size_t kSamples = 300U;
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

kinetic::features::MultiHorizonOfiConfig
config(const std::size_t count) noexcept {
  kinetic::features::MultiHorizonOfiConfig value{};
  value.half_life_ns = {1'000'000U, 10'000'000U, 100'000'000U, 1'000'000'000U};
  value.horizon_count = count;
  value.max_abs_ofi_lots = 1'000'000.0;
  return value;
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
  record.size_lots = 8U;
  return record;
}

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

Distribution benchmarkAccumulator(const std::size_t count,
                                  const std::uint64_t generation, bool &valid,
                                  double &sink) noexcept {
  kinetic::features::MultiHorizonOfiAccumulator accumulator{};
  const auto plan = kinetic::features::MultiHorizonOfiAccumulator::buildPlan(
      config(count), generation);
  valid = valid && plan.valid() && accumulator.activate(plan, 1U).activated();
  std::uint64_t now_ns = 1U;
  const auto batch = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      now_ns += kTimestampStepNs;
      const auto result =
          accumulator.observe(index % 2U == 0U ? 8.0 : -8.0, now_ns);
      valid = valid && result.applied();
      sink += result.values[count - 1U];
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

Distribution benchmarkPipeline(const std::size_t count,
                               const std::uint64_t generation, bool &valid,
                               double &sink) noexcept {
  kinetic::pde::PdeParameters parameters{};
  parameters.dx = 1.0F;
  Pipeline pipeline(parameters);
  const auto plan =
      Pipeline::buildMultiHorizonOfiPlan(config(count), generation);
  valid = valid && plan.valid() &&
          pipeline.activateMultiHorizonOfiPlan(plan, 1U).activated();
  std::uint64_t sequence = 0U;
  std::uint64_t now_ns = 1U;
  const auto batch = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      ++sequence;
      now_ns += kTimestampStepNs;
      const auto result =
          pipeline.processEvent(7U, alternatingRecord(sequence), now_ns);
      valid =
          valid && result.status == kinetic::pipeline::ProcessStatus::Applied;
      sink += static_cast<double>(result.quantity_after);
    }
  };
  for (std::size_t warmup = 0U; warmup < kWarmup; ++warmup) {
    batch();
  }
  Distribution distribution{};
  for (std::size_t sample = 0U; sample < kSamples; ++sample) {
    distribution.samples[sample] = measurePerOperation(batch);
  }
  const auto features = pipeline.features(now_ns);
  valid = valid && features.valid &&
          features.ofi_mode == kinetic::features::OfiMode::StationaryMulti &&
          features.ofi_horizon_count == count;
  sink += features.ofi_horizons[count - 1U];
  distribution.sort();
  return distribution;
}

} // namespace

int main() {
  bool valid = true;
  double sink = 0.0;
  std::array<Distribution, kinetic::features::kMaxOfiHorizons> direct{};
  std::array<Distribution, kinetic::features::kMaxOfiHorizons> pipeline{};
  for (std::size_t index = 0U; index < direct.size(); ++index) {
    const std::size_t count = index + 1U;
    direct[index] = benchmarkAccumulator(
        count, static_cast<std::uint64_t>(count), valid, sink);
    pipeline[index] = benchmarkPipeline(
        count, static_cast<std::uint64_t>(count), valid, sink);
  }

  std::cout << "multi_horizon_ofi_gate=" << (valid ? "pass" : "fail")
            << " batch_size=" << kBatchSize;
  for (std::size_t index = 0U; index < direct.size(); ++index) {
    const std::size_t count = index + 1U;
    std::cout << " direct_" << count
              << "_p50_ns=" << direct[index].quantile(0.50) << " direct_"
              << count << "_p99_ns=" << direct[index].quantile(0.99)
              << " pipeline_" << count
              << "_p50_ns=" << pipeline[index].quantile(0.50) << " pipeline_"
              << count << "_p99_ns=" << pipeline[index].quantile(0.99);
  }
  std::cout << " direct_4_minus_1_p50_ns="
            << static_cast<std::int64_t>(direct[3U].quantile(0.50)) -
                   static_cast<std::int64_t>(direct[0U].quantile(0.50))
            << " pipeline_4_minus_1_p50_ns="
            << static_cast<std::int64_t>(pipeline[3U].quantile(0.50)) -
                   static_cast<std::int64_t>(pipeline[0U].quantile(0.50))
            << " sink=" << sink << '\n';
  return valid ? 0 : 1;
}
