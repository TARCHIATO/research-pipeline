#include "kinetic/signal/SignalWireAdapter.h"

#include <array>
#include <cassert>
#include <thread>

namespace {

kinetic::signal::SignalPublicationInput
publicationInput(const std::uint64_t sequence) noexcept {
  kinetic::signal::SignalPublicationInput input{};
  input.signal.status = kinetic::signal::PressureSignalStatus::Applied;
  input.signal.regime = kinetic::signal::PressureRegime::BidDominant;
  input.signal.score = 0.25;
  input.signal.confidence = 0.5;
  input.signal.plan_generation = 30U;
  input.signal.pressure_generation = 20U;
  input.signal.kinetic_sequence = sequence;
  input.pressure.status =
      kinetic::features::MultiHorizonPressureStatus::Applied;
  input.pressure.pressure = 0.25;
  input.pressure.raw_pressure = 0.5;
  input.pressure.plan_generation = 20U;
  input.pressure.ofi_generation = 10U;
  input.qualified_signal_generation = 30U;
  input.qualified_pressure_generation = 20U;
  input.qualified_ofi_generation = 10U;
  input.evaluation_timestamp_ns = sequence;
  input.publishable_ready = true;
  return input;
}

} // namespace

int main() {
  using namespace kinetic::signal;
  BoundedSignalPublicationQueue<8U> input{};
  SignalWireAdapter<2U> adapter{};
  SignalPublisher publisher{};
  std::array<PublishedSignalRecord, 5U> records{};
  for (std::uint64_t sequence = 1U; sequence <= 4U; ++sequence) {
    const auto published = publisher.publish(publicationInput(sequence));
    assert(published.published());
    records[sequence - 1U] = published.record;
  }

  assert(adapter.poll(input).status == SignalWireAdapterStatus::InputEmpty);
  assert(input.tryEnqueue(records[0]).enqueued());
  assert(adapter.poll(input).forwarded());
  assert(input.tryEnqueue(records[1]).enqueued());
  assert(adapter.poll(input).forwarded());
  assert(adapter.wireSize() == 2U);

  assert(input.tryEnqueue(records[2]).enqueued());
  const auto backpressure = adapter.poll(input);
  assert(backpressure.status == SignalWireAdapterStatus::SinkBackpressure);
  assert(adapter.hasPendingFrame());
  assert(input.tryEnqueue(records[3]).enqueued());
  assert(input.size() == 1U);
  assert(adapter.poll(input).status ==
         SignalWireAdapterStatus::SinkBackpressure);
  assert(input.size() == 1U);

  SignalWirePopResult popped = adapter.tryPopWire();
  assert(popped.popped());
  PublishedSignalRecord decoded{};
  assert(decodeSignalWireFrame(popped.frame, decoded).valid());
  assert(decoded.kinetic_sequence == 1U);
  assert(adapter.poll(input).forwarded());
  assert(!adapter.hasPendingFrame());
  assert(input.size() == 1U);

  popped = adapter.tryPopWire();
  assert(popped.popped());
  assert(decodeSignalWireFrame(popped.frame, decoded).valid());
  assert(decoded.kinetic_sequence == 2U);
  assert(adapter.poll(input).forwarded());
  assert(input.size() == 0U);

  popped = adapter.tryPopWire();
  assert(popped.popped());
  assert(decodeSignalWireFrame(popped.frame, decoded).valid());
  assert(decoded.kinetic_sequence == 3U);
  popped = adapter.tryPopWire();
  assert(popped.popped());
  assert(decodeSignalWireFrame(popped.frame, decoded).valid());
  assert(decoded.kinetic_sequence == 4U);
  assert(adapter.tryPopWire().status == SignalWirePopStatus::Empty);

  assert(publisher.advanceOutputEpochQuiescent());
  const auto transition = publisher.publish(publicationInput(5U));
  assert(transition.published());
  records[4] = transition.record;
  assert(input.recoverQuiescent(4U, 4U, 2U));
  assert(input.tryEnqueue(records[4]).enqueued());
  assert(adapter.poll(input).status == SignalWireAdapterStatus::ResetRequired);
  assert(adapter.wireSize() == 0U);
  assert(adapter.acknowledgeReset(3U).status ==
         SignalWireAdapterStatus::ResetAcknowledgementRejected);
  assert(adapter.acknowledgeReset(2U).forwarded());
  popped = adapter.tryPopWire();
  assert(popped.popped());
  assert(decodeSignalWireFrame(popped.frame, decoded).valid());
  assert(decoded.kinetic_sequence == 5U);
  assert(decoded.output_epoch == 2U);

  const auto &producer = adapter.producerCounters();
  assert(producer.poll_attempts == 8U);
  assert(producer.forwarded == 5U);
  assert(producer.input_empty == 1U);
  assert(producer.reset_required == 1U);
  assert(producer.sink_backpressure == 2U);
  assert(producer.acknowledgement_attempts == 2U);
  assert(producer.acknowledgement_rejected == 1U);
  const auto &consumer = adapter.consumerCounters();
  assert(consumer.pop_attempts == 6U);
  assert(consumer.popped == 5U);
  assert(consumer.empty == 1U);

  assert(!adapter.recoverQuiescent(0U, 0U, 0U));
  assert(adapter.recoverQuiescent(2U, 5U, 5U));
  assert(!adapter.faulted());
  assert(!adapter.hasPendingFrame());
  assert(adapter.wireSize() == 0U);

  {
    constexpr std::uint64_t count = 10'000U;
    BoundedSignalPublicationQueue<64U> concurrent_input{};
    SignalWireAdapter<64U> concurrent_adapter{};
    SignalPublisher concurrent_publisher{};
    std::thread wire_consumer([&] {
      for (std::uint64_t expected = 1U; expected <= count;) {
        const SignalWirePopResult wire = concurrent_adapter.tryPopWire();
        if (!wire.popped()) {
          std::this_thread::yield();
          continue;
        }
        PublishedSignalRecord record{};
        assert(decodeSignalWireFrame(wire.frame, record).valid());
        assert(record.kinetic_sequence == expected);
        ++expected;
      }
    });
    for (std::uint64_t sequence = 1U; sequence <= count; ++sequence) {
      const auto published =
          concurrent_publisher.publish(publicationInput(sequence));
      assert(published.published());
      assert(concurrent_input.tryEnqueue(published.record).enqueued());
      for (;;) {
        const SignalWireAdapterResult forwarded =
            concurrent_adapter.poll(concurrent_input);
        if (forwarded.forwarded()) {
          break;
        }
        assert(forwarded.status == SignalWireAdapterStatus::SinkBackpressure);
        std::this_thread::yield();
      }
    }
    wire_consumer.join();
    assert(!concurrent_adapter.faulted());
    assert(!concurrent_adapter.hasPendingFrame());
    assert(concurrent_adapter.wireSize() == 0U);
    assert(concurrent_adapter.producerCounters().forwarded == count);
    assert(concurrent_adapter.consumerCounters().popped == count);
  }
  return 0;
}
