#include "kinetic/signal/SignalTransportPump.h"

#include <array>
#include <cassert>
#include <cstddef>

namespace {

struct FakeTransport final {
  std::array<kinetic::signal::SignalWireFrame, 8U> frames{};
  std::size_t size{};
  bool running{};
  bool accept{true};
  bool closed{};
  bool faulted{};
  bool start_succeeds{true};
  bool stop_succeeds{true};
  bool recover_succeeds{true};
};

bool start(void *context) noexcept {
  auto &transport = *static_cast<FakeTransport *>(context);
  if (!transport.start_succeeds || transport.faulted) {
    return false;
  }
  transport.running = true;
  return true;
}

kinetic::signal::SignalTransportSendStatus
trySend(void *context, const kinetic::signal::SignalWireFrame &frame) noexcept {
  auto &transport = *static_cast<FakeTransport *>(context);
  if (transport.faulted) {
    return kinetic::signal::SignalTransportSendStatus::Faulted;
  }
  if (transport.closed || !transport.running) {
    return kinetic::signal::SignalTransportSendStatus::Closed;
  }
  if (!transport.accept || transport.size == transport.frames.size()) {
    return kinetic::signal::SignalTransportSendStatus::Backpressure;
  }
  transport.frames[transport.size++] = frame;
  return kinetic::signal::SignalTransportSendStatus::Sent;
}

bool stop(void *context) noexcept {
  auto &transport = *static_cast<FakeTransport *>(context);
  if (!transport.stop_succeeds) {
    return false;
  }
  transport.running = false;
  return true;
}

bool recover(void *context) noexcept {
  auto &transport = *static_cast<FakeTransport *>(context);
  if (!transport.recover_succeeds) {
    return false;
  }
  transport.running = false;
  transport.closed = false;
  transport.faulted = false;
  return true;
}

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

template <std::size_t Capacity>
void forwardNative(kinetic::signal::SignalPublisher &publisher,
                   kinetic::signal::BoundedSignalPublicationQueue<8U> &input,
                   kinetic::signal::SignalWireAdapter<Capacity> &adapter,
                   const std::uint64_t sequence) noexcept {
  const auto published = publisher.publish(publicationInput(sequence));
  assert(published.published());
  assert(input.tryEnqueue(published.record).enqueued());
  assert(adapter.poll(input).forwarded());
}

} // namespace

int main() {
  using namespace kinetic::signal;
  SignalTransportPump pump{};
  assert(pump.start().status == SignalTransportPumpStatus::NotConfigured);
  assert(pump.configureQuiescent({}).status ==
         SignalTransportPumpStatus::InvalidEndpoint);

  FakeTransport transport{};
  const SignalTransportEndpoint endpoint{&transport, start, trySend, stop,
                                         recover};
  assert(pump.configureQuiescent(endpoint).status ==
         SignalTransportPumpStatus::Configured);
  assert(pump.start().status == SignalTransportPumpStatus::Started);
  assert(transport.running);

  BoundedSignalPublicationQueue<8U> input{};
  SignalWireAdapter<4U> adapter{};
  SignalPublisher publisher{};
  assert(pump.pumpOne(adapter).status == SignalTransportPumpStatus::InputEmpty);

  forwardNative(publisher, input, adapter, 1U);
  assert(pump.pumpOne(adapter).sent());
  assert(transport.size == 1U);

  transport.accept = false;
  forwardNative(publisher, input, adapter, 2U);
  assert(pump.pumpOne(adapter).status ==
         SignalTransportPumpStatus::Backpressure);
  assert(pump.hasPendingFrame());
  forwardNative(publisher, input, adapter, 3U);
  assert(adapter.wireSize() == 1U);
  assert(pump.pumpOne(adapter).status ==
         SignalTransportPumpStatus::Backpressure);
  assert(adapter.wireSize() == 1U);
  transport.accept = true;
  assert(pump.pumpOne(adapter).sent());
  assert(!pump.hasPendingFrame());
  assert(adapter.wireSize() == 1U);
  assert(pump.pumpOne(adapter).sent());

  transport.closed = true;
  forwardNative(publisher, input, adapter, 4U);
  assert(pump.pumpOne(adapter).status ==
         SignalTransportPumpStatus::TransportClosed);
  assert(pump.lifecycle() == SignalTransportLifecycle::Stopped);
  assert(pump.hasPendingFrame());
  transport.closed = false;
  assert(pump.start().status == SignalTransportPumpStatus::Started);
  assert(pump.pumpOne(adapter).sent());

  forwardNative(publisher, input, adapter, 5U);
  assert(pump.requestDrain().status ==
         SignalTransportPumpStatus::DrainRequested);
  assert(pump.pumpOne(adapter).sent());
  assert(pump.pumpOne(adapter).status ==
         SignalTransportPumpStatus::DrainComplete);
  assert(pump.lifecycle() == SignalTransportLifecycle::Stopped);
  assert(!transport.running);

  assert(pump.start().status == SignalTransportPumpStatus::Started);
  transport.faulted = true;
  forwardNative(publisher, input, adapter, 6U);
  assert(pump.pumpOne(adapter).status ==
         SignalTransportPumpStatus::TransportFaulted);
  assert(pump.lifecycle() == SignalTransportLifecycle::Faulted);
  assert(pump.hasPendingFrame());
  assert(pump.recoverQuiescent().status ==
         SignalTransportPumpStatus::Configured);
  assert(pump.start().status == SignalTransportPumpStatus::Started);
  assert(pump.pumpOne(adapter).sent());

  assert(pump.requestDrain().status ==
         SignalTransportPumpStatus::DrainRequested);
  assert(pump.pumpOne(adapter).status ==
         SignalTransportPumpStatus::DrainComplete);

  assert(transport.size == 6U);
  for (std::size_t index = 0U; index < transport.size; ++index) {
    PublishedSignalRecord decoded{};
    assert(decodeSignalWireFrame(transport.frames[index], decoded).valid());
    assert(decoded.kinetic_sequence == index + 1U);
  }

  const auto &counters = pump.counters();
  assert(counters.configuration_attempts == 2U);
  assert(counters.configured == 1U);
  assert(counters.invalid_endpoints == 1U);
  assert(counters.start_attempts == 5U);
  assert(counters.started == 4U);
  assert(counters.start_rejections == 1U);
  assert(counters.sent == 6U);
  assert(counters.input_empty == 1U);
  assert(counters.backpressure == 2U);
  assert(counters.transport_closed == 1U);
  assert(counters.transport_faults == 1U);
  assert(counters.drain_requests == 2U);
  assert(counters.drain_completions == 2U);
  assert(counters.recovery_attempts == 1U);
  assert(counters.recoveries == 1U);

  {
    FakeTransport failing_start{};
    failing_start.start_succeeds = false;
    SignalTransportPump failing_pump{};
    const SignalTransportEndpoint failing_endpoint{&failing_start, start,
                                                   trySend, stop, recover};
    assert(failing_pump.configureQuiescent(failing_endpoint).status ==
           SignalTransportPumpStatus::Configured);
    assert(failing_pump.start().status ==
           SignalTransportPumpStatus::TransportFaulted);
    assert(failing_pump.lifecycle() == SignalTransportLifecycle::Faulted);
    failing_start.recover_succeeds = false;
    assert(failing_pump.recoverQuiescent().status ==
           SignalTransportPumpStatus::RecoveryRejected);
  }

  {
    FakeTransport failing_stop{};
    failing_stop.stop_succeeds = false;
    SignalTransportPump failing_pump{};
    const SignalTransportEndpoint failing_endpoint{&failing_stop, start,
                                                   trySend, stop, recover};
    assert(failing_pump.configureQuiescent(failing_endpoint).status ==
           SignalTransportPumpStatus::Configured);
    assert(failing_pump.start().status == SignalTransportPumpStatus::Started);
    assert(failing_pump.requestDrain().status ==
           SignalTransportPumpStatus::DrainRequested);
    SignalWireAdapter<2U> empty_adapter{};
    assert(failing_pump.pumpOne(empty_adapter).status ==
           SignalTransportPumpStatus::TransportFaulted);
    assert(failing_pump.lifecycle() == SignalTransportLifecycle::Faulted);
  }
  return 0;
}
