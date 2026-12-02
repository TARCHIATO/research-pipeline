#include "kinetic/signal/SignalOutputConsumer.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;
using Queue = kinetic::signal::BoundedSignalPublicationQueue<64U>;
constexpr std::size_t kWarmup = 30U;
constexpr std::size_t kSamples = 500U;
constexpr std::size_t kBatchSize = 32U;
constexpr std::size_t kTotalOperations = (kWarmup + kSamples) * kBatchSize;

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

kinetic::signal::SignalPublicationInput
publicationInput(const std::uint64_t sequence) noexcept {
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
    const auto result = publisher.publish(publicationInput(sequence));
    valid = valid && result.published();
    records.push_back(result.record);
  }
  return records;
}

struct EpochRecords final {
  kinetic::signal::PublishedSignalRecord initial{};
  kinetic::signal::PublishedSignalRecord transition{};
};

EpochRecords makeEpochRecords(bool &valid) noexcept {
  kinetic::signal::SignalPublisher publisher{};
  const auto initial = publisher.publish(publicationInput(1U));
  valid = valid && initial.published();
  valid = valid && publisher.advanceOutputEpochQuiescent();
  const auto transition = publisher.publish(publicationInput(2U));
  valid = valid && transition.published();
  return {initial.record, transition.record};
}

void enqueueBatch(
    Queue &queue,
    const std::vector<kinetic::signal::PublishedSignalRecord> &records,
    std::size_t &offset, bool &valid) noexcept {
  for (std::size_t index = 0U; index < kBatchSize; ++index) {
    valid = valid && queue.tryEnqueue(records[offset++]).enqueued();
  }
}

Distribution benchmarkDirectPop(
    const std::vector<kinetic::signal::PublishedSignalRecord> &records,
    bool &valid, std::uint64_t &sink) noexcept {
  Queue queue{};
  std::size_t offset = 0U;
  const auto batch = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      const auto result = queue.tryPop();
      valid = valid && result.popped();
      sink += result.record.payload_checksum;
    }
  };
  for (std::size_t warmup = 0U; warmup < kWarmup; ++warmup) {
    enqueueBatch(queue, records, offset, valid);
    batch();
  }
  Distribution distribution{};
  for (std::size_t sample = 0U; sample < kSamples; ++sample) {
    enqueueBatch(queue, records, offset, valid);
    distribution.samples[sample] = measurePerOperation(batch);
  }
  distribution.sort();
  return distribution;
}

Distribution benchmarkIntegratedAcceptance(
    const std::vector<kinetic::signal::PublishedSignalRecord> &records,
    bool &valid, std::uint64_t &sink) noexcept {
  Queue queue{};
  kinetic::signal::SignalOutputConsumer consumer{};
  std::size_t offset = 0U;
  const auto batch = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      const auto result = consumer.poll(queue);
      valid = valid && result.accepted();
      sink += result.record.payload_checksum;
    }
  };
  for (std::size_t warmup = 0U; warmup < kWarmup; ++warmup) {
    enqueueBatch(queue, records, offset, valid);
    batch();
  }
  Distribution distribution{};
  for (std::size_t sample = 0U; sample < kSamples; ++sample) {
    enqueueBatch(queue, records, offset, valid);
    distribution.samples[sample] = measurePerOperation(batch);
  }
  distribution.sort();
  return distribution;
}

Distribution benchmarkEmptyPoll(bool &valid, std::uint64_t &sink) noexcept {
  Queue queue{};
  kinetic::signal::SignalOutputConsumer consumer{};
  const auto batch = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      const auto result = consumer.poll(queue);
      valid = valid && result.status ==
                           kinetic::signal::SignalOutputConsumerStatus::Empty;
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

bool prepareTransition(kinetic::signal::SignalOutputConsumer &consumer,
                       Queue &queue, const EpochRecords &records) noexcept {
  if (!consumer.seedQuiescent(1U, 0U, 0U) || !queue.recoverQuiescent() ||
      !queue.tryEnqueue(records.initial).enqueued() ||
      !consumer.poll(queue).accepted()) {
    return false;
  }
  return queue.recoverQuiescent(records.initial.publication_sequence,
                                records.initial.kinetic_sequence, 2U) &&
         queue.tryEnqueue(records.transition).enqueued();
}

Distribution benchmarkTransition(const EpochRecords &records, bool &valid,
                                 std::uint64_t &sink) noexcept {
  std::array<Queue, kBatchSize> queues{};
  std::array<kinetic::signal::SignalOutputConsumer, kBatchSize> consumers{};
  const auto prepare = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      valid =
          valid && prepareTransition(consumers[index], queues[index], records);
    }
  };
  const auto batch = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      const auto result = consumers[index].poll(queues[index]);
      valid = valid &&
              result.status ==
                  kinetic::signal::SignalOutputConsumerStatus::ResetRequired;
      sink += result.record.payload_checksum;
    }
  };
  for (std::size_t warmup = 0U; warmup < kWarmup; ++warmup) {
    prepare();
    batch();
  }
  Distribution distribution{};
  for (std::size_t sample = 0U; sample < kSamples; ++sample) {
    prepare();
    distribution.samples[sample] = measurePerOperation(batch);
  }
  distribution.sort();
  return distribution;
}

Distribution benchmarkResetPending(const EpochRecords &records, bool &valid,
                                   std::uint64_t &sink) noexcept {
  Queue queue{};
  kinetic::signal::SignalOutputConsumer consumer{};
  valid = valid && prepareTransition(consumer, queue, records);
  valid =
      valid && consumer.poll(queue).status ==
                   kinetic::signal::SignalOutputConsumerStatus::ResetRequired;
  const auto batch = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      const auto result = consumer.poll(queue);
      valid = valid &&
              result.status ==
                  kinetic::signal::SignalOutputConsumerStatus::ResetPending;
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

Distribution benchmarkAcknowledgement(const EpochRecords &records, bool &valid,
                                      std::uint64_t &sink) noexcept {
  std::array<Queue, kBatchSize> queues{};
  std::array<kinetic::signal::SignalOutputConsumer, kBatchSize> consumers{};
  const auto prepare = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      valid =
          valid && prepareTransition(consumers[index], queues[index], records);
      valid = valid &&
              consumers[index].poll(queues[index]).status ==
                  kinetic::signal::SignalOutputConsumerStatus::ResetRequired;
    }
  };
  const auto batch = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      const auto result = consumers[index].acknowledgeReset(2U);
      valid = valid && result.accepted();
      sink += result.record.payload_checksum;
    }
  };
  for (std::size_t warmup = 0U; warmup < kWarmup; ++warmup) {
    prepare();
    batch();
  }
  Distribution distribution{};
  for (std::size_t sample = 0U; sample < kSamples; ++sample) {
    prepare();
    distribution.samples[sample] = measurePerOperation(batch);
  }
  distribution.sort();
  return distribution;
}

} // namespace

int main() {
  bool valid = true;
  std::uint64_t sink = 0U;
  const auto records = makeRecords(valid);
  const EpochRecords epoch_records = makeEpochRecords(valid);
  const Distribution direct_pop = benchmarkDirectPop(records, valid, sink);
  const Distribution integrated =
      benchmarkIntegratedAcceptance(records, valid, sink);
  const Distribution empty = benchmarkEmptyPoll(valid, sink);
  const Distribution transition =
      benchmarkTransition(epoch_records, valid, sink);
  const Distribution pending =
      benchmarkResetPending(epoch_records, valid, sink);
  const Distribution acknowledgement =
      benchmarkAcknowledgement(epoch_records, valid, sink);
  std::cout << "signal_output_consumer_gate=" << (valid ? "pass" : "fail")
            << " queue_capacity=64"
            << " batch_size=" << kBatchSize << " samples=" << kSamples
            << " direct_pop_p50_ns=" << direct_pop.quantile(0.50)
            << " direct_pop_p99_ns=" << direct_pop.quantile(0.99)
            << " integrated_accept_p50_ns=" << integrated.quantile(0.50)
            << " integrated_accept_p99_ns=" << integrated.quantile(0.99)
            << " gate_increment_p50_ns="
            << static_cast<std::int64_t>(integrated.quantile(0.50)) -
                   static_cast<std::int64_t>(direct_pop.quantile(0.50))
            << " empty_p50_ns=" << empty.quantile(0.50)
            << " empty_p99_ns=" << empty.quantile(0.99)
            << " transition_p50_ns=" << transition.quantile(0.50)
            << " transition_p99_ns=" << transition.quantile(0.99)
            << " reset_pending_p50_ns=" << pending.quantile(0.50)
            << " reset_pending_p99_ns=" << pending.quantile(0.99)
            << " acknowledgement_p50_ns=" << acknowledgement.quantile(0.50)
            << " acknowledgement_p99_ns=" << acknowledgement.quantile(0.99)
            << " sink=" << sink << '\n';
  return valid ? 0 : 1;
}
