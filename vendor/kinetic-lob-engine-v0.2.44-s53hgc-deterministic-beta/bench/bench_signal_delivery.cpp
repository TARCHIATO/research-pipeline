#include "kinetic/pipeline/KineticPipeline.h"
#include "kinetic/signal/SignalPublicationQueue.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;
using Pipeline = kinetic::pipeline::KineticPipeline<64U>;
constexpr std::size_t kWarmup = 30U;
constexpr std::size_t kSamples = 500U;
constexpr std::size_t kBatchSize = 32U;
constexpr std::size_t kTotalOperations = (kWarmup + kSamples) * kBatchSize;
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

kinetic::signal::SignalDeploymentEvidence signalEvidence() noexcept {
  kinetic::signal::SignalDeploymentEvidence value{};
  value.signal_plan_generation = 20U;
  value.pressure_plan_generation = 10U;
  value.sample_count = 100'000U;
  value.direct_p50_ns = 30U;
  value.direct_p99_ns = 50U;
  value.event_p50_ns = 150U;
  value.event_p99_ns = 250U;
  value.end_to_end_p50_ns = 300U;
  value.end_to_end_p99_ns = 500U;
  value.end_to_end_p999_ns = 750U;
  value.incremental_p50_ns = 150U;
  value.owner_thread_affinity = true;
  value.target_host_qualified = true;
  value.sanitizers_qualified = true;
  return value;
}

bool configure(Pipeline &pipeline) noexcept {
  kinetic::features::MultiHorizonOfiConfig ofi_config{};
  ofi_config.half_life_ns = {1'000'000U, 10'000'000U, 100'000'000U, 0U};
  ofi_config.horizon_count = 3U;
  const auto ofi = Pipeline::buildMultiHorizonOfiPlan(ofi_config, 1U);
  kinetic::features::OfiDeploymentBudget ofi_budget{};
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
  kinetic::signal::SignalDeploymentBudget signal_budget{};
  return pipeline
      .activateQualifiedPressureSignalPlan(signal, signal_budget,
                                           signalEvidence())
      .activated();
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

kinetic::signal::SignalPublicationInput
directInput(const std::uint64_t sequence) noexcept {
  kinetic::signal::SignalPublicationInput input{};
  input.signal.status = kinetic::signal::PressureSignalStatus::Applied;
  input.signal.regime = kinetic::signal::PressureRegime::BidDominant;
  input.signal.score = 0.35;
  input.signal.confidence = 0.35;
  input.signal.plan_generation = 20U;
  input.signal.pressure_generation = 10U;
  input.signal.kinetic_sequence = sequence;
  input.pressure.status =
      kinetic::features::MultiHorizonPressureStatus::Applied;
  input.pressure.pressure = 0.35;
  input.pressure.raw_pressure = 0.35;
  input.pressure.plan_generation = 10U;
  input.pressure.ofi_generation = 1U;
  input.qualified_signal_generation = 20U;
  input.qualified_pressure_generation = 10U;
  input.qualified_ofi_generation = 1U;
  input.evaluation_timestamp_ns = sequence;
  input.publishable_ready = true;
  return input;
}

std::vector<kinetic::signal::PublishedSignalRecord> makeRecords(bool &valid) {
  std::vector<kinetic::signal::PublishedSignalRecord> records{};
  records.reserve(kTotalOperations);
  kinetic::signal::SignalPublisher publisher{};
  for (std::uint64_t sequence = 1U; sequence <= kTotalOperations; ++sequence) {
    const auto result = publisher.publish(directInput(sequence));
    valid = valid && result.published();
    records.push_back(result.record);
  }
  return records;
}

Distribution benchmarkDirectEnqueue(
    const std::vector<kinetic::signal::PublishedSignalRecord> &records,
    bool &valid, std::uint64_t &sink) noexcept {
  kinetic::signal::BoundedSignalPublicationQueue<64U> queue{};
  std::size_t offset = 0U;
  const auto enqueue_batch = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      const auto result = queue.tryEnqueue(records[offset++]);
      valid = valid && result.enqueued();
      sink += static_cast<std::uint8_t>(result.status);
    }
  };
  const auto drain = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      const auto result = queue.tryPop();
      valid = valid && result.popped();
      sink += result.record.payload_checksum;
    }
  };
  for (std::size_t warmup = 0U; warmup < kWarmup; ++warmup) {
    enqueue_batch();
    drain();
  }
  Distribution distribution{};
  for (std::size_t sample = 0U; sample < kSamples; ++sample) {
    distribution.samples[sample] = measurePerOperation(enqueue_batch);
    drain();
  }
  distribution.sort();
  return distribution;
}

Distribution benchmarkBackpressure(bool &valid, std::uint64_t &sink) noexcept {
  kinetic::pde::PdeParameters parameters{};
  parameters.dx = 1.0F;
  Pipeline pipeline(parameters);
  kinetic::signal::BoundedSignalPublicationQueue<2U> queue{};
  valid = valid && configure(pipeline);
  for (std::uint64_t sequence = 1U; sequence <= 2U; ++sequence) {
    const auto process = pipeline.processEvent(7U, alternatingRecord(sequence),
                                               sequence * kTimestampStepNs);
    const auto delivery =
        pipeline.publishPressureSignalTo(queue, sequence * kTimestampStepNs);
    valid = valid &&
            process.status == kinetic::pipeline::ProcessStatus::Applied &&
            delivery.enqueued();
  }
  const auto process =
      pipeline.processEvent(7U, alternatingRecord(3U), 3U * kTimestampStepNs);
  valid = valid && process.status == kinetic::pipeline::ProcessStatus::Applied;
  const auto batch = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      const auto result =
          pipeline.publishPressureSignalTo(queue, 3U * kTimestampStepNs);
      valid =
          valid &&
          result.status ==
              kinetic::pipeline::PipelineSignalDeliveryStatus::SinkBackpressure;
      sink += static_cast<std::uint8_t>(result.status);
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

Distribution benchmarkPipeline(const bool deliver_to_queue, bool &valid,
                               std::uint64_t &sink) noexcept {
  kinetic::pde::PdeParameters parameters{};
  parameters.dx = 1.0F;
  Pipeline pipeline(parameters);
  kinetic::signal::BoundedSignalPublicationQueue<64U> queue{};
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
      if (deliver_to_queue) {
        const auto delivery = pipeline.publishPressureSignalTo(queue, now_ns);
        valid = valid && delivery.enqueued();
        sink += static_cast<std::uint8_t>(delivery.status);
      } else {
        const auto publication = pipeline.publishPressureSignal(now_ns);
        valid = valid && publication.published();
        sink += publication.publication.record.payload_checksum;
      }
    }
  };
  const auto drain = [&] {
    if (!deliver_to_queue) {
      return;
    }
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      const auto result = queue.tryPop();
      valid = valid && result.popped();
      sink += result.record.payload_checksum;
    }
  };
  for (std::size_t warmup = 0U; warmup < kWarmup; ++warmup) {
    batch();
    drain();
  }
  Distribution distribution{};
  for (std::size_t sample = 0U; sample < kSamples; ++sample) {
    distribution.samples[sample] = measurePerOperation(batch);
    drain();
  }
  distribution.sort();
  return distribution;
}

} // namespace

int main() {
  bool valid = true;
  std::uint64_t sink = 0U;
  const auto records = makeRecords(valid);
  const Distribution direct_enqueue =
      benchmarkDirectEnqueue(records, valid, sink);
  const Distribution backpressure = benchmarkBackpressure(valid, sink);
  const Distribution publication = benchmarkPipeline(false, valid, sink);
  const Distribution delivery = benchmarkPipeline(true, valid, sink);
  std::cout << "signal_delivery_gate=" << (valid ? "pass" : "fail")
            << " queue_capacity=64"
            << " batch_size=" << kBatchSize << " samples=" << kSamples
            << " direct_enqueue_p50_ns=" << direct_enqueue.quantile(0.50)
            << " direct_enqueue_p99_ns=" << direct_enqueue.quantile(0.99)
            << " backpressure_p50_ns=" << backpressure.quantile(0.50)
            << " backpressure_p99_ns=" << backpressure.quantile(0.99)
            << " publication_p50_ns=" << publication.quantile(0.50)
            << " publication_p99_ns=" << publication.quantile(0.99)
            << " delivery_p50_ns=" << delivery.quantile(0.50)
            << " delivery_p99_ns=" << delivery.quantile(0.99)
            << " delivery_p999_ns=" << delivery.quantile(0.999)
            << " enqueue_increment_p50_ns="
            << static_cast<std::int64_t>(delivery.quantile(0.50)) -
                   static_cast<std::int64_t>(publication.quantile(0.50))
            << " sink=" << sink << '\n';
  return valid ? 0 : 1;
}
