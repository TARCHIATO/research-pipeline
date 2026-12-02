#include "kinetic/features/DecayedOfi.h"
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

std::uint64_t quantile(const std::array<std::uint64_t, kSamples> &sorted,
                       const double fraction) noexcept {
  return sorted[static_cast<std::size_t>(fraction *
                                         static_cast<double>(kSamples - 1U))];
}

} // namespace

int main() {
  kinetic::features::DecayedOfiConfig ofi_config{};
  ofi_config.half_life_ns = 1'000'000U;
  ofi_config.max_abs_ofi_lots = 1'000'000.0;
  const auto direct_plan =
      kinetic::features::DecayedOfiAccumulator::buildPlan(ofi_config, 1U);
  kinetic::features::DecayedOfiAccumulator accumulator{};
  bool valid =
      direct_plan.valid() && accumulator.activate(direct_plan, 1U).activated();
  std::uint64_t direct_now_ns = 1U;
  double sink = 0.0;

  kinetic::pde::PdeParameters parameters{};
  parameters.dx = 1.0F;
  Pipeline cumulative(parameters);
  Pipeline stationary(parameters);
  const auto pipeline_plan = Pipeline::buildOfiDecayPlan(ofi_config, 1U);
  valid =
      valid && stationary.activateOfiDecayPlan(pipeline_plan, 1U).activated();
  std::uint64_t cumulative_sequence = 0U;
  std::uint64_t stationary_sequence = 0U;
  std::uint64_t stationary_now_ns = 1U;

  const auto run_direct_batch = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      direct_now_ns += kTimestampStepNs;
      const double delta = index % 2U == 0U ? 8.0 : -8.0;
      const auto result = accumulator.observe(delta, direct_now_ns);
      valid = valid && result.applied();
      sink += result.current_value;
    }
  };
  const auto run_cumulative_batch = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      ++cumulative_sequence;
      const auto result =
          cumulative.processEvent(7U, alternatingRecord(cumulative_sequence));
      valid =
          valid && result.status == kinetic::pipeline::ProcessStatus::Applied;
      sink += static_cast<double>(result.quantity_after);
    }
  };
  const auto run_stationary_batch = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      ++stationary_sequence;
      stationary_now_ns += kTimestampStepNs;
      const auto result = stationary.processEvent(
          7U, alternatingRecord(stationary_sequence), stationary_now_ns);
      valid =
          valid && result.status == kinetic::pipeline::ProcessStatus::Applied;
      sink += static_cast<double>(result.quantity_after);
    }
  };

  for (std::size_t warmup = 0U; warmup < kWarmup; ++warmup) {
    run_direct_batch();
    run_cumulative_batch();
    run_stationary_batch();
  }

  std::array<std::uint64_t, kSamples> direct_decay_ns{};
  std::array<std::uint64_t, kSamples> cumulative_pipeline_ns{};
  std::array<std::uint64_t, kSamples> stationary_pipeline_ns{};
  for (std::size_t sample = 0U; sample < kSamples; ++sample) {
    direct_decay_ns[sample] = measurePerOperation(run_direct_batch);
    cumulative_pipeline_ns[sample] = measurePerOperation(run_cumulative_batch);
    stationary_pipeline_ns[sample] = measurePerOperation(run_stationary_batch);
  }

  const auto final_features = stationary.features(stationary_now_ns);
  valid = valid && final_features.valid && final_features.ofi_stationary &&
          final_features.ofi_plan_generation == 1U;
  sink += final_features.ofi;
  std::sort(direct_decay_ns.begin(), direct_decay_ns.end());
  std::sort(cumulative_pipeline_ns.begin(), cumulative_pipeline_ns.end());
  std::sort(stationary_pipeline_ns.begin(), stationary_pipeline_ns.end());
  const std::uint64_t cumulative_p50 = quantile(cumulative_pipeline_ns, 0.50);
  const std::uint64_t stationary_p50 = quantile(stationary_pipeline_ns, 0.50);
  const std::int64_t overhead_p50 = static_cast<std::int64_t>(stationary_p50) -
                                    static_cast<std::int64_t>(cumulative_p50);

  std::cout << "stationary_ofi_gate=" << (valid ? "pass" : "fail")
            << " batch_size=" << kBatchSize
            << " direct_decay_p50_ns=" << quantile(direct_decay_ns, 0.50)
            << " direct_decay_p99_ns=" << quantile(direct_decay_ns, 0.99)
            << " cumulative_pipeline_p50_ns=" << cumulative_p50
            << " cumulative_pipeline_p99_ns="
            << quantile(cumulative_pipeline_ns, 0.99)
            << " stationary_pipeline_p50_ns=" << stationary_p50
            << " stationary_pipeline_p99_ns="
            << quantile(stationary_pipeline_ns, 0.99)
            << " stationary_pipeline_p999_ns="
            << quantile(stationary_pipeline_ns, 0.999)
            << " stationary_overhead_p50_ns=" << overhead_p50
            << " sink=" << sink << '\n';
  return valid ? 0 : 1;
}
