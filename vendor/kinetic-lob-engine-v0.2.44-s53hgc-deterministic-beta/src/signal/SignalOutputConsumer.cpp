#include "kinetic/signal/SignalOutputConsumer.h"

#include <limits>

namespace kinetic::signal {

SignalOutputConsumerResult SignalOutputConsumer::acknowledgeReset(
    const std::uint64_t output_epoch) noexcept {
  saturatingIncrement(counters_.acknowledgement_attempts);
  const SignalEpochGateResult epoch_result =
      epoch_gate_.acknowledgeReset(output_epoch);
  if (epoch_result.accepted()) {
    saturatingIncrement(counters_.acknowledgement_accepted);
    saturatingIncrement(counters_.accepted);
    return currentResult(SignalOutputConsumerStatus::Accepted,
                         SignalQueueStatus::Empty, epoch_result.status,
                         epoch_result.record);
  }
  saturatingIncrement(counters_.acknowledgement_rejected);
  return currentResult(SignalOutputConsumerStatus::ResetAcknowledgementRejected,
                       SignalQueueStatus::Empty, epoch_result.status,
                       epoch_result.record);
}

bool SignalOutputConsumer::seedQuiescent(
    const std::uint64_t output_epoch,
    const std::uint64_t last_publication_sequence,
    const std::uint64_t last_kinetic_sequence) noexcept {
  if (!epoch_gate_.seedQuiescent(output_epoch, last_publication_sequence,
                                 last_kinetic_sequence)) {
    saturatingIncrement(counters_.invalid_seeds);
    return false;
  }
  saturatingIncrement(counters_.quiescent_seeds);
  return true;
}

SignalOutputConsumerResult SignalOutputConsumer::handleRecord(
    const PublishedSignalRecord &record) noexcept {
  const SignalEpochGateResult epoch_result = epoch_gate_.observe(record);
  switch (epoch_result.status) {
  case SignalEpochGateStatus::Accepted:
    saturatingIncrement(counters_.accepted);
    return currentResult(SignalOutputConsumerStatus::Accepted,
                         SignalQueueStatus::Popped, epoch_result.status,
                         epoch_result.record);
  case SignalEpochGateStatus::ResetRequired:
    saturatingIncrement(counters_.reset_required);
    return currentResult(SignalOutputConsumerStatus::ResetRequired,
                         SignalQueueStatus::Popped, epoch_result.status,
                         epoch_result.record);
  case SignalEpochGateStatus::ResetPending:
    saturatingIncrement(counters_.reset_pending);
    return currentResult(SignalOutputConsumerStatus::ResetPending,
                         SignalQueueStatus::Popped, epoch_result.status,
                         epoch_result.record);
  case SignalEpochGateStatus::InvalidRecord:
  case SignalEpochGateStatus::EpochRegression:
  case SignalEpochGateStatus::EpochJump:
  case SignalEpochGateStatus::PublicationDiscontinuity:
  case SignalEpochGateStatus::KineticSequenceRegression:
  case SignalEpochGateStatus::NoPendingReset:
  case SignalEpochGateStatus::ResetEpochMismatch:
  case SignalEpochGateStatus::Faulted:
    saturatingIncrement(counters_.epoch_gate_rejected);
    return currentResult(SignalOutputConsumerStatus::EpochGateRejected,
                         SignalQueueStatus::Popped, epoch_result.status,
                         epoch_result.record);
  }
  saturatingIncrement(counters_.epoch_gate_rejected);
  return currentResult(SignalOutputConsumerStatus::EpochGateRejected,
                       SignalQueueStatus::Popped, epoch_result.status,
                       epoch_result.record);
}

SignalOutputConsumerResult SignalOutputConsumer::currentResult(
    const SignalOutputConsumerStatus status,
    const SignalQueueStatus queue_status,
    const SignalEpochGateStatus epoch_status,
    const PublishedSignalRecord &record) const noexcept {
  SignalOutputConsumerResult result{};
  result.status = status;
  result.queue_status = queue_status;
  result.epoch_status = epoch_status;
  result.record = record;
  result.active_epoch = epoch_gate_.activeEpoch();
  result.pending_epoch = epoch_gate_.pendingEpoch();
  return result;
}

void SignalOutputConsumer::saturatingIncrement(std::uint64_t &value) noexcept {
  if (value != std::numeric_limits<std::uint64_t>::max()) {
    ++value;
  }
}

} // namespace kinetic::signal
