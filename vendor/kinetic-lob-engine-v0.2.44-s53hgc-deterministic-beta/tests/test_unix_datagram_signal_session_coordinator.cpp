#include "kinetic/signal/UnixDatagramSignalSessionCoordinator.h"

#include <cassert>
#include <cstdint>
#include <fcntl.h>
#include <span>
#include <sys/socket.h>
#include <unistd.h>

namespace {

struct SocketPair final {
  int sender{-1};
  int receiver{-1};
};

SocketPair makeSocketPair() {
  int descriptors[2]{-1, -1};
  assert(::socketpair(AF_UNIX, SOCK_DGRAM, 0, descriptors) == 0);
  return {descriptors[0], descriptors[1]};
}

void closeSocketPair(SocketPair &pair) noexcept {
  if (pair.sender >= 0) {
    (void)::close(pair.sender);
    pair.sender = -1;
  }
  if (pair.receiver >= 0) {
    (void)::close(pair.receiver);
    pair.receiver = -1;
  }
}

kinetic::signal::SignalPublicationInput
input(const std::uint64_t kinetic_sequence) noexcept {
  kinetic::signal::SignalPublicationInput value{};
  value.signal.status = kinetic::signal::PressureSignalStatus::Applied;
  value.signal.regime = kinetic::signal::PressureRegime::BidDominant;
  value.signal.score = 0.25;
  value.signal.confidence = 0.5;
  value.signal.plan_generation = 30U;
  value.signal.pressure_generation = 20U;
  value.signal.kinetic_sequence = kinetic_sequence;
  value.pressure.status =
      kinetic::features::MultiHorizonPressureStatus::Applied;
  value.pressure.pressure = 0.25;
  value.pressure.raw_pressure = 0.5;
  value.pressure.plan_generation = 20U;
  value.pressure.ofi_generation = 10U;
  value.qualified_signal_generation = 30U;
  value.qualified_pressure_generation = 20U;
  value.qualified_ofi_generation = 10U;
  value.evaluation_timestamp_ns = kinetic_sequence;
  value.publishable_ready = true;
  return value;
}

void activateHandshake(kinetic::signal::SignalSessionSender &sender,
                       kinetic::signal::SignalSessionReceiver &receiver,
                       const std::uint64_t session_id,
                       const std::uint64_t generation,
                       const std::uint64_t output_epoch,
                       const std::uint64_t last_publication_sequence,
                       const std::uint64_t last_kinetic_sequence) {
  const auto offer =
      sender.prepareOffer(session_id, generation, output_epoch,
                          last_publication_sequence, last_kinetic_sequence);
  assert(offer.status == kinetic::signal::SignalSessionStatus::OfferPrepared);
  const auto ack = receiver.acceptOffer(offer.offer, generation);
  assert(ack.status == kinetic::signal::SignalSessionStatus::AckPrepared);
  const auto commit = sender.acceptAck(ack.ack);
  assert(commit.status == kinetic::signal::SignalSessionStatus::CommitPrepared);
  assert(receiver.acceptCommit(commit.commit).active());
  assert(sender.confirmCommitDelivered().active());
}

} // namespace

int main() {
  using namespace kinetic::signal;

  UnixDatagramSignalEndpoint endpoint{};
  UnixDatagramSignalReceiver receiver{};
  SignalTransportPump pump{};
  SignalSessionSender sender_session{};
  SignalSessionReceiver receiver_session{};
  UnixDatagramSignalSessionCoordinator coordinator{
      sender_session, receiver_session, endpoint, receiver, pump};
  BoundedSignalPublicationQueue<4U> queue{};
  SignalWireAdapter<4U> adapter{};
  SignalPublisher publisher{};

  SocketPair first = makeSocketPair();
  const auto first_transport =
      coordinator.replaceTransportQuiescent(first.sender, first.receiver);
  assert(first_transport.status ==
         UnixDatagramSignalCoordinatorStatus::TransportReplaced);
  assert(first_transport.transport_generation == 1U);
  closeSocketPair(first);
  assert(endpoint.generation() == 1U);
  assert(receiver.generation() == 1U);

  activateHandshake(sender_session, receiver_session, 1U, 1U, 1U, 0U, 0U);
  assert(coordinator.activate().status ==
         UnixDatagramSignalCoordinatorStatus::Activated);
  assert(coordinator.state() == UnixDatagramSignalCoordinatorState::Running);
  assert(coordinator.replaceTransportQuiescent(-1, -1).status ==
         UnixDatagramSignalCoordinatorStatus::InvalidState);

  const auto published_one = publisher.publish(input(1U));
  assert(published_one.published());
  assert(queue.tryEnqueue(published_one.record).enqueued());
  assert(adapter.poll(queue).forwarded());
  assert(pump.pumpOne(adapter).sent());
  const auto received_one = receiver.pollOne();
  assert(received_one.accepted());
  assert(received_one.record.publication_sequence == 1U);

  assert(coordinator.requestStop().status ==
         UnixDatagramSignalCoordinatorStatus::StopRequested);
  const auto first_stop = coordinator.advanceStop(adapter);
  assert(first_stop.status == UnixDatagramSignalCoordinatorStatus::Stopped);
  assert(sender_session.state() == SignalSessionState::Idle);
  assert(receiver_session.state() == SignalSessionState::Idle);
  assert(pump.lifecycle() == SignalTransportLifecycle::Stopped);
  assert(!receiver.running());

  SocketPair second = makeSocketPair();
  const auto second_transport =
      coordinator.replaceTransportQuiescent(second.sender, second.receiver);
  assert(second_transport.status ==
         UnixDatagramSignalCoordinatorStatus::TransportReplaced);
  assert(second_transport.transport_generation == 2U);
  closeSocketPair(second);
  activateHandshake(sender_session, receiver_session, 2U, 2U, 1U, 1U, 1U);
  assert(coordinator.activate().status ==
         UnixDatagramSignalCoordinatorStatus::Activated);

  const auto published_two = publisher.publish(input(2U));
  assert(published_two.published());
  assert(queue.tryEnqueue(published_two.record).enqueued());
  assert(adapter.poll(queue).forwarded());
  assert(pump.pumpOne(adapter).sent());
  const auto received_two = receiver.pollOne();
  assert(received_two.accepted());
  assert(received_two.record.publication_sequence == 2U);
  assert(coordinator.requestStop().accepted());
  assert(coordinator.advanceStop(adapter).status ==
         UnixDatagramSignalCoordinatorStatus::Stopped);

  SocketPair partial = makeSocketPair();
  const auto failed_replacement =
      coordinator.replaceTransportQuiescent(-1, partial.receiver);
  assert(failed_replacement.status ==
         UnixDatagramSignalCoordinatorStatus::DescriptorReplacementRejected);
  assert(coordinator.state() == UnixDatagramSignalCoordinatorState::Faulted);
  assert(!endpoint.configured());
  assert(!receiver.configured());
  assert(endpoint.generation() == 2U);
  assert(receiver.generation() == 3U);
  closeSocketPair(partial);

  SocketPair recovered = makeSocketPair();
  const auto recovered_transport = coordinator.replaceTransportQuiescent(
      recovered.sender, recovered.receiver);
  assert(recovered_transport.status ==
         UnixDatagramSignalCoordinatorStatus::TransportReplaced);
  assert(recovered_transport.transport_generation == 4U);
  closeSocketPair(recovered);
  assert(endpoint.generation() == 4U);
  assert(receiver.generation() == 4U);
  assert(coordinator.state() == UnixDatagramSignalCoordinatorState::Quiescent);

  activateHandshake(sender_session, receiver_session, 3U, 4U, 1U, 2U, 2U);
  assert(coordinator.activate().accepted());
  assert(coordinator.requestStop().accepted());
  assert(coordinator.advanceStop(adapter).status ==
         UnixDatagramSignalCoordinatorStatus::Stopped);

  SocketPair faulted = makeSocketPair();
  assert(coordinator.replaceTransportQuiescent(faulted.sender, faulted.receiver)
             .transport_generation == 5U);
  closeSocketPair(faulted);
  activateHandshake(sender_session, receiver_session, 4U, 5U, 1U, 2U, 2U);
  assert(coordinator.activate().accepted());
  const auto published_three = publisher.publish(input(3U));
  assert(published_three.published());
  assert(queue.tryEnqueue(published_three.record).enqueued());
  assert(adapter.poll(queue).forwarded());
  assert(receiver.stop().status == UnixDatagramSignalReceiveStatus::Stopped);
  assert(receiver.closeQuiescent());
  assert(pump.pumpOne(adapter).status ==
         SignalTransportPumpStatus::TransportClosed);
  assert(pump.hasPendingFrame());
  assert(coordinator.requestStop().status ==
         UnixDatagramSignalCoordinatorStatus::DrainRejected);
  assert(coordinator.state() == UnixDatagramSignalCoordinatorState::Faulted);
  assert(coordinator.replaceTransportQuiescent(-1, -1).status ==
         UnixDatagramSignalCoordinatorStatus::PendingFrameRejected);
  assert(coordinator.authorizeFaultRecovery(1U).status ==
         UnixDatagramSignalCoordinatorStatus::RecoveryEpochRejected);
  assert(coordinator.authorizeFaultRecovery(2U).status ==
         UnixDatagramSignalCoordinatorStatus::RecoveryEpochAuthorized);
  assert(!pump.hasPendingFrame());
  assert(pump.hasQuarantinedFrame());
  PublishedSignalRecord quarantined_record{};
  assert(decodeSignalWireFrame(
             std::span<const std::byte>(pump.quarantinedFrame().data(),
                                        pump.quarantinedFrame().size()),
             quarantined_record)
             .valid());
  assert(quarantined_record.publication_sequence == 3U);
  assert(quarantined_record.output_epoch == 1U);

  char archive_path[] = "/private/tmp/kinetic-lob-coordinator-XXXXXX";
  const int archive_descriptor = ::mkstemp(archive_path);
  assert(archive_descriptor >= 0);
  const int archive_flags = ::fcntl(archive_descriptor, F_GETFL, 0);
  assert(archive_flags >= 0);
  assert(::fcntl(archive_descriptor, F_SETFL, archive_flags | O_APPEND) == 0);
  PosixSignalQuarantineArchive archive{};
  assert(archive.replaceDescriptorQuiescent(archive_descriptor));
  const auto archived = coordinator.archiveAndReleaseQuarantine(archive);
  assert(archived.status ==
         UnixDatagramSignalCoordinatorStatus::QuarantineArchivedAndReleased);
  assert(archived.archive_id == 1U);
  assert(!pump.hasQuarantinedFrame());
  assert(archive.closeQuiescent());
  assert(::close(archive_descriptor) == 0);
  assert(::unlink(archive_path) == 0);

  assert(publisher.advanceOutputEpochQuiescent());
  assert(queue.recoverQuiescent(3U, 3U, 2U));
  assert(adapter.recoverQuiescent(2U, 3U, 3U));
  SocketPair post_fault = makeSocketPair();
  const auto post_fault_transport = coordinator.replaceTransportQuiescent(
      post_fault.sender, post_fault.receiver);
  assert(post_fault_transport.transport_generation == 6U);
  closeSocketPair(post_fault);

  activateHandshake(sender_session, receiver_session, 5U, 6U, 1U, 3U, 3U);
  assert(coordinator.activate().status ==
         UnixDatagramSignalCoordinatorStatus::RecoveryContractMismatch);
  assert(sender_session.state() == SignalSessionState::Idle);
  assert(receiver_session.state() == SignalSessionState::Idle);

  activateHandshake(sender_session, receiver_session, 6U, 6U, 2U, 3U, 3U);
  assert(coordinator.activate().accepted());
  const auto published_four = publisher.publish(input(4U));
  assert(published_four.published());
  assert(published_four.record.output_epoch == 2U);
  assert(queue.tryEnqueue(published_four.record).enqueued());
  assert(adapter.poll(queue).forwarded());
  assert(pump.pumpOne(adapter).sent());
  const auto received_four = receiver.pollOne();
  assert(received_four.accepted());
  assert(received_four.record.publication_sequence == 4U);
  assert(received_four.record.output_epoch == 2U);
  assert(coordinator.requestStop().accepted());
  assert(coordinator.advanceStop(adapter).status ==
         UnixDatagramSignalCoordinatorStatus::Stopped);

  const auto &counters = coordinator.counters();
  assert(counters.activations == 5U);
  assert(counters.stops == 4U);
  assert(counters.replacements == 5U);
  assert(counters.replacement_rollbacks == 1U);
  assert(counters.recovery_epoch_authorizations == 1U);
  assert(counters.quarantined_frames == 1U);
  assert(counters.recovery_contract_rejections == 1U);
  assert(counters.archives_released == 1U);
  assert(pump.counters().pending_frame_quarantines == 1U);
  assert(pump.counters().quarantine_releases == 1U);
  return 0;
}
