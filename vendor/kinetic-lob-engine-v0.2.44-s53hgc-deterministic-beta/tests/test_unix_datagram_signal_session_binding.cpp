#include "kinetic/signal/UnixDatagramSignalSessionBinding.h"

#include <cassert>
#include <sys/socket.h>
#include <unistd.h>

namespace {

kinetic::signal::SignalPublicationInput input() noexcept {
  kinetic::signal::SignalPublicationInput value{};
  value.signal.status = kinetic::signal::PressureSignalStatus::Applied;
  value.signal.regime = kinetic::signal::PressureRegime::BidDominant;
  value.signal.score = 0.25;
  value.signal.confidence = 0.5;
  value.signal.plan_generation = 30U;
  value.signal.pressure_generation = 20U;
  value.signal.kinetic_sequence = 1U;
  value.pressure.status =
      kinetic::features::MultiHorizonPressureStatus::Applied;
  value.pressure.pressure = 0.25;
  value.pressure.raw_pressure = 0.5;
  value.pressure.plan_generation = 20U;
  value.pressure.ofi_generation = 10U;
  value.qualified_signal_generation = 30U;
  value.qualified_pressure_generation = 20U;
  value.qualified_ofi_generation = 10U;
  value.evaluation_timestamp_ns = 1U;
  value.publishable_ready = true;
  return value;
}

} // namespace

int main() {
  using namespace kinetic::signal;
  int descriptors[2]{-1, -1};
  assert(::socketpair(AF_UNIX, SOCK_DGRAM, 0, descriptors) == 0);

  UnixDatagramSignalEndpoint endpoint{};
  UnixDatagramSignalReceiver receiver{};
  assert(endpoint.replaceDescriptorQuiescent(descriptors[0]));
  assert(receiver.replaceDescriptorQuiescent(descriptors[1]));
  (void)::close(descriptors[0]);
  (void)::close(descriptors[1]);
  assert(endpoint.generation() == 1U);
  assert(receiver.generation() == 1U);

  SignalTransportPump pump{};
  assert(pump.configureQuiescent(endpoint.endpoint()).status ==
         SignalTransportPumpStatus::Configured);
  SignalSessionSender sender_session{};
  SignalSessionReceiver receiver_session{};
  assert(startSessionBoundReceiver(receiver_session, receiver).status ==
         UnixDatagramSignalSessionBindingStatus::SessionNotActive);
  assert(startSessionBoundSender(sender_session, endpoint, pump).status ==
         UnixDatagramSignalSessionBindingStatus::SessionNotActive);

  const auto offer = sender_session.prepareOffer(1U, 1U, 1U, 0U, 0U);
  const auto ack = receiver_session.acceptOffer(offer.offer, 1U);
  const auto commit = sender_session.acceptAck(ack.ack);
  assert(receiver_session.acceptCommit(commit.commit).active());
  assert(sender_session.confirmCommitDelivered().active());

  assert(startSessionBoundReceiver(receiver_session, receiver).status ==
         UnixDatagramSignalSessionBindingStatus::ReceiverStarted);
  assert(startSessionBoundSender(sender_session, endpoint, pump).status ==
         UnixDatagramSignalSessionBindingStatus::SenderStarted);

  SignalPublisher publisher{};
  const auto published = publisher.publish(input());
  assert(published.published());
  BoundedSignalPublicationQueue<4U> queue{};
  SignalWireAdapter<4U> adapter{};
  assert(queue.tryEnqueue(published.record).enqueued());
  assert(adapter.poll(queue).forwarded());
  assert(pump.pumpOne(adapter).sent());
  const auto received = receiver.pollOne();
  assert(received.accepted());
  assert(received.record.publication_sequence == 1U);

  assert(pump.requestDrain().status ==
         SignalTransportPumpStatus::DrainRequested);
  assert(pump.pumpOne(adapter).status ==
         SignalTransportPumpStatus::DrainComplete);
  assert(receiver.stop().status == UnixDatagramSignalReceiveStatus::Stopped);
  assert(sender_session.endQuiescent().status == SignalSessionStatus::Ended);
  assert(receiver_session.endQuiescent().status == SignalSessionStatus::Ended);
  return 0;
}
