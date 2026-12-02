#include "kinetic/signal/UnixDatagramSignalEndpoint.h"

#include <array>
#include <cassert>
#include <cerrno>
#include <cstddef>
#include <sys/socket.h>
#include <unistd.h>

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

void forwardNative(kinetic::signal::SignalPublisher &publisher,
                   kinetic::signal::BoundedSignalPublicationQueue<8U> &input,
                   kinetic::signal::SignalWireAdapter<4U> &adapter,
                   const std::uint64_t sequence) noexcept {
  const auto published = publisher.publish(publicationInput(sequence));
  assert(published.published());
  assert(input.tryEnqueue(published.record).enqueued());
  assert(adapter.poll(input).forwarded());
}

kinetic::signal::SignalWireFrame receiveFrame(const int descriptor) noexcept {
  kinetic::signal::SignalWireFrame frame{};
  const ssize_t received =
      ::recv(descriptor, frame.data(), frame.size(), MSG_DONTWAIT);
  assert(received == static_cast<ssize_t>(frame.size()));
  return frame;
}

} // namespace

int main() {
  using namespace kinetic::signal;
  UnixDatagramSignalEndpoint transport{};
  assert(!transport.replaceDescriptorQuiescent(-1));

  int stream_pair[2]{-1, -1};
  assert(::socketpair(AF_UNIX, SOCK_STREAM, 0, stream_pair) == 0);
  assert(!transport.replaceDescriptorQuiescent(stream_pair[0]));
  (void)::close(stream_pair[0]);
  (void)::close(stream_pair[1]);

  int first_pair[2]{-1, -1};
  assert(::socketpair(AF_UNIX, SOCK_DGRAM, 0, first_pair) == 0);
  assert(transport.replaceDescriptorQuiescent(first_pair[0]));
  (void)::close(first_pair[0]);
  assert(transport.configured());
  assert(transport.generation() == 1U);

  SignalTransportPump pump{};
  assert(pump.configureQuiescent(transport.endpoint()).status ==
         SignalTransportPumpStatus::Configured);
  assert(pump.start().status == SignalTransportPumpStatus::Started);
  assert(transport.running());
  assert(!transport.closeQuiescent());

  BoundedSignalPublicationQueue<8U> input{};
  SignalWireAdapter<4U> adapter{};
  SignalPublisher publisher{};
  forwardNative(publisher, input, adapter, 1U);
  assert(pump.pumpOne(adapter).sent());
  PublishedSignalRecord decoded{};
  SignalWireFrame received = receiveFrame(first_pair[1]);
  assert(decodeSignalWireFrame(received, decoded).valid());
  assert(decoded.kinetic_sequence == 1U);

  const SignalTransportEndpoint direct = transport.endpoint();
  SignalTransportSendStatus fill_status = SignalTransportSendStatus::Sent;
  for (std::size_t attempt = 0U; attempt < 1'000'000U; ++attempt) {
    fill_status = direct.try_send(direct.context, received);
    if (fill_status != SignalTransportSendStatus::Sent) {
      break;
    }
  }
  assert(fill_status == SignalTransportSendStatus::Backpressure);
  for (;;) {
    std::array<std::byte, kSignalWireFrameBytes> discard{};
    const ssize_t result =
        ::recv(first_pair[1], discard.data(), discard.size(), MSG_DONTWAIT);
    if (result < 0) {
      assert(errno == EAGAIN || errno == EWOULDBLOCK);
      break;
    }
    assert(result == static_cast<ssize_t>(discard.size()));
  }

  forwardNative(publisher, input, adapter, 2U);
  (void)::close(first_pair[1]);
  const auto closed = pump.pumpOne(adapter);
  assert(closed.status == SignalTransportPumpStatus::TransportClosed);
  assert(pump.hasPendingFrame());
  assert(!transport.running());

  int second_pair[2]{-1, -1};
  assert(::socketpair(AF_UNIX, SOCK_DGRAM, 0, second_pair) == 0);
  assert(transport.replaceDescriptorQuiescent(second_pair[0]));
  (void)::close(second_pair[0]);
  assert(transport.generation() == 2U);
  assert(pump.start().status == SignalTransportPumpStatus::Started);
  assert(pump.pumpOne(adapter).sent());
  received = receiveFrame(second_pair[1]);
  assert(decodeSignalWireFrame(received, decoded).valid());
  assert(decoded.kinetic_sequence == 2U);

  assert(pump.requestDrain().status ==
         SignalTransportPumpStatus::DrainRequested);
  assert(pump.pumpOne(adapter).status ==
         SignalTransportPumpStatus::DrainComplete);
  assert(!transport.running());
  assert(transport.closeQuiescent());
  assert(!transport.configured());
  (void)::close(second_pair[1]);

  const auto &counters = transport.counters();
  assert(counters.descriptor_replacement_attempts == 4U);
  assert(counters.descriptor_replacements == 2U);
  assert(counters.invalid_descriptors == 2U);
  assert(counters.starts == 2U);
  assert(counters.sent >= 2U);
  assert(counters.backpressure == 1U);
  assert(counters.closed == 1U);
  assert(counters.faults == 0U);
  assert(counters.stops == 1U);
  return 0;
}
