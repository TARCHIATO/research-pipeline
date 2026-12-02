#include "kinetic/ipc/ConsumerPump.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>

namespace {

using Clock = std::chrono::steady_clock;
constexpr std::size_t kSamples = 200U;
using Pipeline = kinetic::pipeline::KineticPipeline<1024U>;
using Data = kinetic::ipc::DataRing<8U>;
using Controls = kinetic::ipc::ControlRing<8U>;
using Pump = kinetic::ipc::ConsumerPump<8U, 8U, 1024U>;

kinetic::contract::CanonicalRecord
addRecord(const std::uint64_t sequence) noexcept {
  kinetic::contract::CanonicalRecord record{};
  record.kinetic_sequence = sequence;
  record.feed_sequence = sequence;
  record.instrument_id = 42U;
  record.event_type = kinetic::contract::EventType::Add;
  record.side = sequence % 2U == 0U ? kinetic::contract::Side::Bid
                                    : kinetic::contract::Side::Ask;
  record.order_id = sequence;
  record.price_ticks = static_cast<std::int32_t>(sequence % 192U) - 96;
  record.size_lots = 1U + (sequence % 31U);
  return record;
}

template <typename Function>
std::uint64_t measureNanoseconds(Function &&function) noexcept {
  const auto begin = Clock::now();
  function();
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - begin)
          .count());
}

std::uint64_t quantile(const std::array<std::uint64_t, kSamples> &sorted,
                       const double fraction) noexcept {
  return sorted[static_cast<std::size_t>(fraction *
                                         static_cast<double>(kSamples - 1U))];
}

kinetic::pde::PdeParameters parameters() noexcept {
  kinetic::pde::PdeParameters value{};
  value.dx = 1.0F;
  return value;
}

bool activate(Pipeline &pipeline, const std::uint64_t now_ns) noexcept {
  kinetic::pipeline::DensityPipelineConfig config{};
  const auto plan = Pipeline::buildDensityExecutionPlan(config, 1U);
  return plan.valid() &&
         pipeline.activateDensityExecutionPlan(plan, now_ns).activated() &&
         pipeline.evaluateDensityIfDue(now_ns).applied();
}

} // namespace

int main() {
  bool valid = true;
  double sink = 0.0;
  std::array<std::uint64_t, kSamples> legacy_empty_ns{};
  std::array<std::uint64_t, kSamples> scheduled_clean_ns{};
  std::array<std::uint64_t, kSamples> scheduled_waiting_ns{};
  std::array<std::uint64_t, kSamples> event_due_ns{};
  std::array<std::uint64_t, kSamples> idle_time_due_ns{};

  Data legacy_data{};
  Controls legacy_controls{};
  kinetic::ipc::ControlBlock legacy_block{};
  Pipeline legacy_pipeline(parameters());
  Pump legacy_pump(legacy_data, legacy_controls, legacy_block, legacy_pipeline,
                   7U);

  Data clean_data{};
  Controls clean_controls{};
  kinetic::ipc::ControlBlock clean_block{};
  Pipeline clean_pipeline(parameters(), {64U, 1'000'000U, 0U});
  Pump clean_pump(clean_data, clean_controls, clean_block, clean_pipeline, 7U);
  valid = valid && activate(clean_pipeline, 1'000U);

  Data waiting_data{};
  Controls waiting_controls{};
  kinetic::ipc::ControlBlock waiting_block{};
  Pipeline waiting_pipeline(parameters(), {64U, 1'000'000U, 0U});
  Pump waiting_pump(waiting_data, waiting_controls, waiting_block,
                    waiting_pipeline, 7U);
  valid = valid && activate(waiting_pipeline, 1'000U);
  valid = valid && waiting_data.tryPush(addRecord(1U));
  const auto waiting_seed = waiting_pump.pollScheduled(8U, 1'001U);
  valid = valid && waiting_seed.consumer.applied_records == 1U &&
          waiting_seed.density.status ==
              kinetic::pipeline::ScheduledDensityStatus::NotDue;

  for (std::size_t sample = 0U; sample < kSamples; ++sample) {
    legacy_empty_ns[sample] = measureNanoseconds([&] {
      const auto result = legacy_pump.poll(8U);
      valid = valid && !result.progress;
      sink += static_cast<double>(result.data_records);
    });
    scheduled_clean_ns[sample] = measureNanoseconds([&] {
      const auto result = clean_pump.pollScheduled(
          8U, 1'001U + static_cast<std::uint64_t>(sample));
      valid = valid && !result.consumer.progress &&
              result.density.status ==
                  kinetic::pipeline::ScheduledDensityStatus::NotDue;
      sink += static_cast<double>(result.density.decision.pending_events);
    });
    scheduled_waiting_ns[sample] = measureNanoseconds([&] {
      const auto result = waiting_pump.pollScheduled(
          8U, 1'002U + static_cast<std::uint64_t>(sample));
      valid =
          valid && result.density.decision.disposition ==
                       kinetic::pipeline::DensityScheduleDisposition::Waiting;
      sink += static_cast<double>(result.density.decision.pending_events);
    });
  }

  Data event_data{};
  Controls event_controls{};
  kinetic::ipc::ControlBlock event_block{};
  Pipeline event_pipeline(parameters(), {1U, 1'000'000U, 0U});
  Pump event_pump(event_data, event_controls, event_block, event_pipeline, 7U);
  valid = valid && activate(event_pipeline, 10'000U);
  for (std::size_t sample = 0U; sample < kSamples; ++sample) {
    const std::uint64_t sequence = static_cast<std::uint64_t>(sample) + 1U;
    valid = valid && event_data.tryPush(addRecord(sequence));
    event_due_ns[sample] = measureNanoseconds([&] {
      const auto result = event_pump.pollScheduled(
          8U, 10'001U + static_cast<std::uint64_t>(sample));
      valid = valid && result.consumer.applied_records == 1U &&
              result.density.applied() &&
              result.density.decision.trigger ==
                  kinetic::pipeline::DensityScheduleTrigger::EventCount;
      sink += result.density.evaluation.evaluation.diagnostics.source_mass;
    });
  }

  Data idle_data{};
  Controls idle_controls{};
  kinetic::ipc::ControlBlock idle_block{};
  Pipeline idle_pipeline(parameters(), {0U, 100U, 0U});
  Pump idle_pump(idle_data, idle_controls, idle_block, idle_pipeline, 7U);
  valid = valid && activate(idle_pipeline, 20'000U);
  for (std::size_t sample = 0U; sample < kSamples; ++sample) {
    const std::uint64_t sequence = static_cast<std::uint64_t>(sample) + 1U;
    const std::uint64_t event_time =
        20'001U + static_cast<std::uint64_t>(sample) * 100U;
    valid = valid && idle_data.tryPush(addRecord(sequence));
    const auto consumed = idle_pump.pollScheduled(8U, event_time);
    valid = valid && consumed.consumer.applied_records == 1U;
    idle_time_due_ns[sample] = measureNanoseconds([&] {
      const auto result = idle_pump.pollScheduled(8U, event_time + 99U);
      valid = valid && !result.consumer.progress && result.density.applied() &&
              result.density.decision.trigger ==
                  kinetic::pipeline::DensityScheduleTrigger::ElapsedTime;
      sink += result.density.evaluation.evaluation.diagnostics.source_mass;
    });
  }

  std::sort(legacy_empty_ns.begin(), legacy_empty_ns.end());
  std::sort(scheduled_clean_ns.begin(), scheduled_clean_ns.end());
  std::sort(scheduled_waiting_ns.begin(), scheduled_waiting_ns.end());
  std::sort(event_due_ns.begin(), event_due_ns.end());
  std::sort(idle_time_due_ns.begin(), idle_time_due_ns.end());
  std::cout << "scheduled_consumer_gate=" << (valid ? "pass" : "fail")
            << " legacy_empty_p50_ns=" << quantile(legacy_empty_ns, 0.50)
            << " clean_p50_ns=" << quantile(scheduled_clean_ns, 0.50)
            << " waiting_p50_ns=" << quantile(scheduled_waiting_ns, 0.50)
            << " event_due_p50_ns=" << quantile(event_due_ns, 0.50)
            << " event_due_p99_ns=" << quantile(event_due_ns, 0.99)
            << " idle_due_p50_ns=" << quantile(idle_time_due_ns, 0.50)
            << " idle_due_p99_ns=" << quantile(idle_time_due_ns, 0.99)
            << " sink=" << sink << '\n';
  return valid ? 0 : 1;
}
