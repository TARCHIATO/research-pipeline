#include "kinetic/signal/SignalPublicationQueue.h"

#include <cassert>
#include <cstdint>
#include <thread>

namespace {

kinetic::signal::SignalPublicationInput input(const std::uint64_t sequence,
                                              const std::uint64_t now_ns) {
  kinetic::signal::SignalPublicationInput value{};
  value.signal.status = kinetic::signal::PressureSignalStatus::Applied;
  value.signal.regime = kinetic::signal::PressureRegime::BidDominant;
  value.signal.score = 0.25;
  value.signal.confidence = 0.25;
  value.signal.plan_generation = 20U;
  value.signal.pressure_generation = 10U;
  value.signal.kinetic_sequence = sequence;
  value.pressure.status =
      kinetic::features::MultiHorizonPressureStatus::Applied;
  value.pressure.pressure = 0.25;
  value.pressure.raw_pressure = 0.25;
  value.pressure.plan_generation = 10U;
  value.pressure.ofi_generation = 1U;
  value.qualified_signal_generation = 20U;
  value.qualified_pressure_generation = 10U;
  value.qualified_ofi_generation = 1U;
  value.evaluation_timestamp_ns = now_ns;
  value.publishable_ready = true;
  return value;
}

} // namespace

int main() {
  using Queue = kinetic::signal::BoundedSignalPublicationQueue<2U>;
  using kinetic::signal::SignalQueueStatus;

  Queue queue{};
  kinetic::signal::SignalPublisher publisher{};
  assert(queue.capacity() == 2U);
  assert(queue.producerReady());
  assert(queue.tryPop().status == SignalQueueStatus::Empty);

  const auto first = publisher.publish(input(1U, 100U));
  const auto second = publisher.publish(input(2U, 200U));
  const auto third = publisher.publish(input(3U, 300U));
  assert(first.published() && second.published() && third.published());
  assert(queue.tryEnqueue(first.record).enqueued());
  assert(queue.tryEnqueue(second.record).enqueued());
  assert(!queue.producerReady());
  assert(queue.tryEnqueue(third.record).status ==
         SignalQueueStatus::FullInvalidated);
  assert(queue.faulted());
  assert(queue.tryPop().status == SignalQueueStatus::Faulted);
  assert(queue.tryEnqueue(third.record).status == SignalQueueStatus::Faulted);

  assert(queue.recoverQuiescent());
  publisher.reset();
  assert(!queue.faulted());
  const auto recovered = publisher.publish(input(1U, 400U));
  assert(queue.tryEnqueue(recovered.record).enqueued());
  const auto popped = queue.tryPop();
  assert(popped.popped());
  assert(popped.record.publication_sequence == 1U);
  assert(popped.record.kinetic_sequence == 1U);
  assert(queue.tryPop().status == SignalQueueStatus::Empty);

  assert(queue.recoverQuiescent());
  publisher.reset();
  auto corrupted = publisher.publish(input(1U, 500U)).record;
  corrupted.score += 1.0F;
  assert(queue.tryEnqueue(corrupted).status ==
         SignalQueueStatus::InvalidRecord);
  assert(queue.faulted());

  assert(queue.recoverQuiescent());
  publisher.reset();
  auto discontinuous = publisher.publish(input(1U, 600U)).record;
  discontinuous.publication_sequence = 2U;
  discontinuous.payload_checksum =
      kinetic::signal::SignalPublisher::checksum(discontinuous);
  assert(queue.tryEnqueue(discontinuous).status ==
         SignalQueueStatus::PublicationSequenceDiscontinuity);
  assert(!queue.recoverQuiescent(0U, 1U));
  assert(queue.faulted());
  assert(queue.recoverQuiescent(10U, 20U, 2U));
  auto resumed = publisher.publish(input(2U, 700U)).record;
  resumed.publication_sequence = 11U;
  resumed.kinetic_sequence = 21U;
  resumed.payload_checksum =
      kinetic::signal::SignalPublisher::checksum(resumed);
  assert(queue.tryEnqueue(resumed).status ==
         SignalQueueStatus::OutputEpochMismatch);
  assert(queue.recoverQuiescent(10U, 20U, 2U));
  resumed.output_epoch = 2U;
  resumed.payload_checksum =
      kinetic::signal::SignalPublisher::checksum(resumed);
  assert(queue.tryEnqueue(resumed).enqueued());
  const auto resumed_pop = queue.tryPop();
  assert(resumed_pop.popped());
  assert(resumed_pop.record.publication_sequence == 11U);
  assert(resumed_pop.record.kinetic_sequence == 21U);

  const auto &producer = queue.producerCounters();
  assert(producer.attempts == 9U);
  assert(producer.enqueued == 4U);
  assert(producer.full_invalidations == 1U);
  assert(producer.invalid_records == 1U);
  assert(producer.publication_discontinuities == 1U);
  assert(producer.output_epoch_mismatches == 1U);
  assert(producer.faulted_rejections == 1U);
  assert(producer.quiescent_recoveries == 5U);
  assert(producer.invalid_quiescent_recoveries == 1U);
  const auto &consumer = queue.consumerCounters();
  assert(consumer.attempts == 5U);
  assert(consumer.popped == 2U);
  assert(consumer.empty == 2U);
  assert(consumer.faulted_rejections == 1U);

  constexpr std::uint64_t kConcurrentRecords = 10'000U;
  kinetic::signal::BoundedSignalPublicationQueue<64U> concurrent_queue{};
  std::thread consumer_thread([&concurrent_queue] {
    std::uint64_t expected = 1U;
    while (expected <= kConcurrentRecords) {
      const auto result = concurrent_queue.tryPop();
      if (result.status == SignalQueueStatus::Empty) {
        continue;
      }
      assert(result.popped());
      assert(result.record.publication_sequence == expected);
      assert(result.record.kinetic_sequence == expected);
      ++expected;
    }
  });
  kinetic::signal::SignalPublisher concurrent_publisher{};
  for (std::uint64_t sequence = 1U; sequence <= kConcurrentRecords;
       ++sequence) {
    const auto publication =
        concurrent_publisher.publish(input(sequence, 1'000U + sequence));
    assert(publication.published());
    while (!concurrent_queue.producerReady()) {
    }
    assert(concurrent_queue.tryEnqueue(publication.record).enqueued());
  }
  consumer_thread.join();
  assert(!concurrent_queue.faulted());
  assert(concurrent_queue.size() == 0U);
  assert(concurrent_queue.producerCounters().enqueued == kConcurrentRecords);
  assert(concurrent_queue.consumerCounters().popped == kConcurrentRecords);
  return 0;
}
