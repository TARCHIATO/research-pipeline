#include "kinetic/signal/SignalOutputConsumer.h"

#include <cassert>
#include <cstdint>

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
  using Queue = kinetic::signal::BoundedSignalPublicationQueue<4U>;
  using kinetic::signal::SignalEpochGateStatus;
  using kinetic::signal::SignalOutputConsumerStatus;

  Queue queue{};
  kinetic::signal::SignalPublisher publisher{};
  kinetic::signal::SignalOutputConsumer consumer{};

  assert(consumer.poll(queue).status == SignalOutputConsumerStatus::Empty);
  const auto first = publisher.publish(input(1U, 100U));
  const auto second = publisher.publish(input(2U, 200U));
  assert(queue.tryEnqueue(first.record).enqueued());
  assert(queue.tryEnqueue(second.record).enqueued());
  auto result = consumer.poll(queue);
  assert(result.accepted());
  assert(result.record.publication_sequence == 1U);
  result = consumer.poll(queue);
  assert(result.accepted());
  assert(result.record.publication_sequence == 2U);

  assert(publisher.advanceOutputEpochQuiescent());
  assert(queue.recoverQuiescent(2U, 2U, 2U));
  const auto fourth = publisher.publish(input(4U, 400U));
  const auto fifth = publisher.publish(input(5U, 500U));
  assert(queue.tryEnqueue(fourth.record).enqueued());
  assert(queue.tryEnqueue(fifth.record).enqueued());
  result = consumer.poll(queue);
  assert(result.status == SignalOutputConsumerStatus::ResetRequired);
  assert(result.pending_epoch == 2U);
  assert(queue.size() == 1U);
  result = consumer.poll(queue);
  assert(result.status == SignalOutputConsumerStatus::ResetPending);
  assert(queue.size() == 1U);
  result = consumer.acknowledgeReset(3U);
  assert(result.status ==
         SignalOutputConsumerStatus::ResetAcknowledgementRejected);
  assert(result.epoch_status == SignalEpochGateStatus::ResetEpochMismatch);
  result = consumer.acknowledgeReset(2U);
  assert(result.accepted());
  assert(result.record.publication_sequence == 3U);
  result = consumer.poll(queue);
  assert(result.accepted());
  assert(result.record.publication_sequence == 4U);

  auto corrupted = fifth.record;
  corrupted.score += 1.0F;
  assert(queue.tryEnqueue(corrupted).status ==
         kinetic::signal::SignalQueueStatus::InvalidRecord);
  result = consumer.poll(queue);
  assert(result.status == SignalOutputConsumerStatus::QueueFaulted);

  assert(!consumer.seedQuiescent(0U, 0U, 0U));
  assert(consumer.seedQuiescent(2U, 4U, 5U));
  assert(!consumer.faulted());

  const auto &counters = consumer.counters();
  assert(counters.poll_attempts == 7U);
  assert(counters.accepted == 4U);
  assert(counters.empty == 1U);
  assert(counters.reset_required == 1U);
  assert(counters.reset_pending == 1U);
  assert(counters.queue_faulted == 1U);
  assert(counters.acknowledgement_attempts == 2U);
  assert(counters.acknowledgement_accepted == 1U);
  assert(counters.acknowledgement_rejected == 1U);
  assert(counters.quiescent_seeds == 1U);
  assert(counters.invalid_seeds == 1U);
  return 0;
}
