#include "kinetic/signal/SignalTransportSession.h"

#include <cassert>

int main() {
  using namespace kinetic::signal;

  SignalSessionSender sender{};
  SignalSessionReceiver receiver{};
  auto sender_result = sender.prepareOffer(1U, 7U, 2U, 100U, 200U);
  assert(sender_result.status == SignalSessionStatus::OfferPrepared);
  assert(sender_result.state == SignalSessionState::AwaitingAck);
  assert(sender_result.offer.checksum ==
         signalSessionChecksum(sender_result.offer));

  auto receiver_result = receiver.acceptOffer(sender_result.offer, 7U);
  assert(receiver_result.status == SignalSessionStatus::AckPrepared);
  assert(receiver_result.state == SignalSessionState::AwaitingCommit);
  assert(receiver_result.ack.offer_checksum == sender_result.offer.checksum);

  sender_result = sender.acceptAck(receiver_result.ack);
  assert(sender_result.status == SignalSessionStatus::CommitPrepared);
  assert(sender_result.state == SignalSessionState::CommitPrepared);
  assert(sender_result.commit.ack_checksum == receiver_result.ack.checksum);
  assert(!sender_result.active());

  receiver_result = receiver.acceptCommit(sender_result.commit);
  assert(receiver_result.active());
  assert(receiver.state() == SignalSessionState::Active);
  sender_result = sender.confirmCommitDelivered();
  assert(sender_result.active());
  assert(sender.state() == SignalSessionState::Active);

  assert(sender.endQuiescent().status == SignalSessionStatus::Ended);
  assert(receiver.endQuiescent().status == SignalSessionStatus::Ended);

  // Session identity is monotonic across clean stop and fault recovery.
  assert(sender.prepareOffer(1U, 8U, 2U, 100U, 200U).status ==
         SignalSessionStatus::StaleSession);
  assert(sender.state() == SignalSessionState::Idle);
  sender_result = sender.prepareOffer(2U, 8U, 2U, 100U, 200U);
  assert(sender_result.status == SignalSessionStatus::OfferPrepared);

  // Receiver rejects a transport-generation mismatch and latches faulted.
  receiver_result = receiver.acceptOffer(sender_result.offer, 9U);
  assert(receiver_result.status == SignalSessionStatus::GenerationMismatch);
  assert(receiver.state() == SignalSessionState::Faulted);
  assert(receiver.recoverQuiescent().status == SignalSessionStatus::Recovered);

  receiver_result = receiver.acceptOffer(sender_result.offer, 8U);
  assert(receiver_result.status == SignalSessionStatus::AckPrepared);
  auto corrupted_ack = receiver_result.ack;
  corrupted_ack.checksum ^= 1U;
  sender_result = sender.acceptAck(corrupted_ack);
  assert(sender_result.status == SignalSessionStatus::ChecksumMismatch);
  assert(sender.state() == SignalSessionState::Faulted);
  assert(sender.recoverQuiescent().status == SignalSessionStatus::Recovered);
  assert(receiver.recoverQuiescent().status ==
         SignalSessionStatus::InvalidState);
  assert(receiver.state() == SignalSessionState::AwaitingCommit);
  assert(receiver.acceptCommit({}).status ==
         SignalSessionStatus::ChecksumMismatch);
  assert(receiver.recoverQuiescent().status == SignalSessionStatus::Recovered);

  // Empty continuity seeds are valid; half-empty and exhausted seeds are not.
  sender_result = sender.prepareOffer(3U, 10U, 1U, 0U, 0U);
  assert(sender_result.status == SignalSessionStatus::OfferPrepared);
  assert(sender.recoverQuiescent().status == SignalSessionStatus::InvalidState);
  assert(sender.acceptAck({}).status == SignalSessionStatus::ChecksumMismatch);
  assert(sender.recoverQuiescent().status == SignalSessionStatus::Recovered);
  assert(sender.prepareOffer(4U, 10U, 1U, 1U, 0U).status ==
         SignalSessionStatus::InvalidInput);
  assert(sender.state() == SignalSessionState::Idle);

  const auto &sender_counters = sender.counters();
  assert(sender_counters.offers == 3U);
  assert(sender_counters.commits == 1U);
  assert(sender_counters.activations == 1U);
  assert(sender_counters.endings == 1U);
  assert(sender_counters.recoveries == 2U);
  assert(sender_counters.rejections >= 3U);

  const auto &receiver_counters = receiver.counters();
  assert(receiver_counters.acknowledgements == 2U);
  assert(receiver_counters.activations == 1U);
  assert(receiver_counters.endings == 1U);
  assert(receiver_counters.recoveries == 2U);
  return 0;
}
