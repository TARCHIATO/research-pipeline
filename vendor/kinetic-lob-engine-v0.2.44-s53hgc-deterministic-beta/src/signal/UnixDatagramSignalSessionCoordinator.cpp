#include "kinetic/signal/UnixDatagramSignalSessionCoordinator.h"

#include <algorithm>

namespace kinetic::signal {

UnixDatagramSignalCoordinatorResult
UnixDatagramSignalSessionCoordinator::activate() noexcept {
  saturatingIncrement(counters_.activation_attempts);
  if (state_ != UnixDatagramSignalCoordinatorState::Quiescent) {
    saturatingIncrement(counters_.rejections);
    return result(UnixDatagramSignalCoordinatorStatus::InvalidState,
                  SignalTransportPumpStatus::InvalidTransition);
  }
  const SignalSessionOffer &sender_offer = sender_session_.offer();
  const SignalSessionOffer &receiver_offer = receiver_session_.offer();
  const bool matching_session =
      sender_session_.state() == SignalSessionState::Active &&
      receiver_session_.state() == SignalSessionState::Active &&
      sender_offer.session_id != 0U &&
      sender_offer.session_id == receiver_offer.session_id &&
      sender_offer.transport_generation ==
          receiver_offer.transport_generation &&
      sender_offer.transport_generation == endpoint_.generation() &&
      sender_offer.transport_generation == receiver_.generation();
  const bool components_quiescent =
      !endpoint_.running() && !receiver_.running() &&
      pump_.lifecycle() == SignalTransportLifecycle::Stopped &&
      !pump_.hasPendingFrame();
  if (!matching_session || !components_quiescent) {
    saturatingIncrement(counters_.rejections);
    return result(UnixDatagramSignalCoordinatorStatus::ComponentMismatch,
                  SignalTransportPumpStatus::InvalidTransition);
  }
  if (required_recovery_epoch_ != 0U &&
      (sender_offer.output_epoch != required_recovery_epoch_ ||
       sender_offer.session_id <= session_id_)) {
    (void)sender_session_.endQuiescent();
    (void)receiver_session_.endQuiescent();
    saturatingIncrement(counters_.activation_rollbacks);
    saturatingIncrement(counters_.recovery_contract_rejections);
    return result(UnixDatagramSignalCoordinatorStatus::RecoveryContractMismatch,
                  SignalTransportPumpStatus::InvalidTransition);
  }

  session_id_ = sender_offer.session_id;
  transport_generation_ = sender_offer.transport_generation;
  output_epoch_ = sender_offer.output_epoch;
  const UnixDatagramSignalSessionBindingResult receiver_started =
      startSessionBoundReceiver(receiver_session_, receiver_);
  if (receiver_started.status !=
      UnixDatagramSignalSessionBindingStatus::ReceiverStarted) {
    rollbackActivation();
    return result(UnixDatagramSignalCoordinatorStatus::ReceiverStartRejected,
                  SignalTransportPumpStatus::InvalidTransition);
  }
  const UnixDatagramSignalSessionBindingResult sender_started =
      startSessionBoundSender(sender_session_, endpoint_, pump_);
  if (sender_started.status !=
      UnixDatagramSignalSessionBindingStatus::SenderStarted) {
    rollbackActivation();
    return result(UnixDatagramSignalCoordinatorStatus::SenderStartRejected,
                  SignalTransportPumpStatus::TransportFaulted);
  }
  state_ = UnixDatagramSignalCoordinatorState::Running;
  required_recovery_epoch_ = 0U;
  saturatingIncrement(counters_.activations);
  return result(UnixDatagramSignalCoordinatorStatus::Activated,
                SignalTransportPumpStatus::Started);
}

UnixDatagramSignalCoordinatorResult
UnixDatagramSignalSessionCoordinator::requestStop() noexcept {
  if (state_ != UnixDatagramSignalCoordinatorState::Running) {
    saturatingIncrement(counters_.rejections);
    return result(UnixDatagramSignalCoordinatorStatus::InvalidState,
                  SignalTransportPumpStatus::InvalidTransition);
  }
  const SignalTransportPumpResult requested = pump_.requestDrain();
  if (requested.status != SignalTransportPumpStatus::DrainRequested) {
    return failRuntime(UnixDatagramSignalCoordinatorStatus::DrainRejected,
                       requested.status);
  }
  state_ = UnixDatagramSignalCoordinatorState::Draining;
  saturatingIncrement(counters_.stop_requests);
  return result(UnixDatagramSignalCoordinatorStatus::StopRequested,
                requested.status);
}

UnixDatagramSignalCoordinatorResult
UnixDatagramSignalSessionCoordinator::replaceTransportQuiescent(
    const int sender_descriptor, const int receiver_descriptor) noexcept {
  saturatingIncrement(counters_.replacement_attempts);
  if ((state_ != UnixDatagramSignalCoordinatorState::Quiescent &&
       state_ != UnixDatagramSignalCoordinatorState::Faulted) ||
      endpoint_.running() || receiver_.running() || pump_.hasPendingFrame() ||
      (pump_.lifecycle() != SignalTransportLifecycle::Unconfigured &&
       pump_.lifecycle() != SignalTransportLifecycle::Stopped &&
       pump_.lifecycle() != SignalTransportLifecycle::Faulted)) {
    saturatingIncrement(counters_.rejections);
    return result(
        pump_.hasPendingFrame()
            ? UnixDatagramSignalCoordinatorStatus::PendingFrameRejected
            : UnixDatagramSignalCoordinatorStatus::InvalidState,
        SignalTransportPumpStatus::InvalidTransition);
  }
  if (sender_session_.state() == SignalSessionState::Faulted) {
    (void)sender_session_.recoverQuiescent();
  }
  if (receiver_session_.state() == SignalSessionState::Faulted) {
    (void)receiver_session_.recoverQuiescent();
  }
  if (sender_session_.state() != SignalSessionState::Idle ||
      receiver_session_.state() != SignalSessionState::Idle) {
    saturatingIncrement(counters_.rejections);
    return result(UnixDatagramSignalCoordinatorStatus::ComponentMismatch,
                  SignalTransportPumpStatus::InvalidTransition);
  }

  const std::uint64_t current_generation =
      std::max(endpoint_.generation(), receiver_.generation());
  if (current_generation == std::numeric_limits<std::uint64_t>::max()) {
    state_ = UnixDatagramSignalCoordinatorState::Faulted;
    saturatingIncrement(counters_.rejections);
    return result(UnixDatagramSignalCoordinatorStatus::GenerationExhausted,
                  SignalTransportPumpStatus::RecoveryRejected);
  }
  const std::uint64_t target_generation = current_generation + 1U;
  transport_generation_ = target_generation;
  if (!receiver_.replaceDescriptorQuiescentAtGeneration(receiver_descriptor,
                                                        target_generation) ||
      !endpoint_.replaceDescriptorQuiescentAtGeneration(sender_descriptor,
                                                        target_generation)) {
    rollbackDescriptors();
    return result(
        UnixDatagramSignalCoordinatorStatus::DescriptorReplacementRejected,
        SignalTransportPumpStatus::RecoveryRejected);
  }

  SignalTransportPumpResult prepared{};
  if (pump_.lifecycle() == SignalTransportLifecycle::Unconfigured) {
    prepared = pump_.configureQuiescent(endpoint_.endpoint());
  } else {
    prepared = pump_.recoverQuiescent();
  }
  if (prepared.status != SignalTransportPumpStatus::Configured) {
    rollbackDescriptors();
    return result(UnixDatagramSignalCoordinatorStatus::PumpRecoveryRejected,
                  prepared.status);
  }
  state_ = UnixDatagramSignalCoordinatorState::Quiescent;
  saturatingIncrement(counters_.replacements);
  return result(UnixDatagramSignalCoordinatorStatus::TransportReplaced,
                prepared.status);
}

UnixDatagramSignalCoordinatorResult
UnixDatagramSignalSessionCoordinator::authorizeFaultRecovery(
    const std::uint64_t next_output_epoch) noexcept {
  const bool exact_successor =
      output_epoch_ != 0U &&
      output_epoch_ != std::numeric_limits<std::uint64_t>::max() &&
      next_output_epoch == output_epoch_ + 1U;
  if (state_ != UnixDatagramSignalCoordinatorState::Faulted ||
      !pump_.hasPendingFrame() || pump_.hasQuarantinedFrame() ||
      quarantine_sequence_ == std::numeric_limits<std::uint64_t>::max() ||
      !exact_successor || sender_session_.state() != SignalSessionState::Idle ||
      receiver_session_.state() != SignalSessionState::Idle) {
    saturatingIncrement(counters_.rejections);
    return result(UnixDatagramSignalCoordinatorStatus::RecoveryEpochRejected,
                  SignalTransportPumpStatus::InvalidTransition);
  }
  const SignalTransportPumpResult quarantined =
      pump_.quarantinePendingQuiescent();
  if (quarantined.status !=
      SignalTransportPumpStatus::PendingFrameQuarantined) {
    saturatingIncrement(counters_.rejections);
    return result(UnixDatagramSignalCoordinatorStatus::RecoveryEpochRejected,
                  quarantined.status);
  }
  ++quarantine_sequence_;
  required_recovery_epoch_ = next_output_epoch;
  quarantine_request_ = makeSignalQuarantineArchiveRequest(
      quarantine_sequence_, session_id_, transport_generation_, output_epoch_,
      next_output_epoch, pump_.quarantinedFrame());
  archive_receipt_ = {};
  saturatingIncrement(counters_.recovery_epoch_authorizations);
  saturatingIncrement(counters_.quarantined_frames);
  return result(UnixDatagramSignalCoordinatorStatus::RecoveryEpochAuthorized,
                quarantined.status);
}

UnixDatagramSignalCoordinatorResult
UnixDatagramSignalSessionCoordinator::archiveAndReleaseQuarantine(
    PosixSignalQuarantineArchive &archive) noexcept {
  saturatingIncrement(counters_.archive_attempts);
  if ((state_ != UnixDatagramSignalCoordinatorState::Quiescent &&
       state_ != UnixDatagramSignalCoordinatorState::Faulted) ||
      !pump_.hasQuarantinedFrame() || !archive.configured() ||
      archive.faulted() ||
      !validateSignalQuarantineArchiveRequest(quarantine_request_,
                                              pump_.quarantinedFrame())) {
    saturatingIncrement(counters_.archive_rejections);
    return result(UnixDatagramSignalCoordinatorStatus::ArchiveRejected,
                  SignalTransportPumpStatus::InvalidTransition);
  }
  const PosixSignalQuarantineArchiveResult persisted =
      archive.persist(quarantine_request_, pump_.quarantinedFrame());
  if (!persisted.persisted() || !validateSignalQuarantineArchiveReceipt(
                                    quarantine_request_, persisted.receipt)) {
    saturatingIncrement(counters_.archive_rejections);
    return result(UnixDatagramSignalCoordinatorStatus::ArchiveRejected,
                  SignalTransportPumpStatus::TransportFaulted);
  }
  const SignalTransportPumpResult released =
      pump_.releaseQuarantinedFrameQuiescent(quarantine_request_,
                                             persisted.receipt);
  if (released.status != SignalTransportPumpStatus::QuarantineReleased) {
    saturatingIncrement(counters_.archive_rejections);
    return result(
        UnixDatagramSignalCoordinatorStatus::QuarantineReleaseRejected,
        released.status);
  }
  archive_receipt_ = persisted.receipt;
  saturatingIncrement(counters_.archives_released);
  return result(
      UnixDatagramSignalCoordinatorStatus::QuarantineArchivedAndReleased,
      released.status);
}

UnixDatagramSignalCoordinatorResult
UnixDatagramSignalSessionCoordinator::completeStop(
    const SignalTransportPumpStatus pump_status) noexcept {
  const bool receiver_stopped =
      receiver_.stop().status == UnixDatagramSignalReceiveStatus::Stopped;
  const bool sender_ended =
      sender_session_.endQuiescent().status == SignalSessionStatus::Ended;
  const bool receiver_ended =
      receiver_session_.endQuiescent().status == SignalSessionStatus::Ended;
  if (!receiver_stopped || !sender_ended || !receiver_ended) {
    state_ = UnixDatagramSignalCoordinatorState::Faulted;
    saturatingIncrement(counters_.runtime_faults);
    return result(
        !receiver_stopped
            ? UnixDatagramSignalCoordinatorStatus::ReceiverStopRejected
            : UnixDatagramSignalCoordinatorStatus::SessionEndRejected,
        pump_status);
  }
  state_ = UnixDatagramSignalCoordinatorState::Quiescent;
  saturatingIncrement(counters_.stops);
  return result(UnixDatagramSignalCoordinatorStatus::Stopped, pump_status);
}

UnixDatagramSignalCoordinatorResult
UnixDatagramSignalSessionCoordinator::failRuntime(
    const UnixDatagramSignalCoordinatorStatus status,
    const SignalTransportPumpStatus pump_status) noexcept {
  if (receiver_.running()) {
    (void)receiver_.stop();
  }
  if (sender_session_.state() == SignalSessionState::Active) {
    (void)sender_session_.endQuiescent();
  }
  if (receiver_session_.state() == SignalSessionState::Active) {
    (void)receiver_session_.endQuiescent();
  }
  state_ = UnixDatagramSignalCoordinatorState::Faulted;
  saturatingIncrement(counters_.runtime_faults);
  return result(status, pump_status);
}

void UnixDatagramSignalSessionCoordinator::rollbackActivation() noexcept {
  if (receiver_.running()) {
    (void)receiver_.stop();
  }
  if (sender_session_.state() == SignalSessionState::Active) {
    (void)sender_session_.endQuiescent();
  }
  if (receiver_session_.state() == SignalSessionState::Active) {
    (void)receiver_session_.endQuiescent();
  }
  state_ = UnixDatagramSignalCoordinatorState::Faulted;
  saturatingIncrement(counters_.activation_rollbacks);
}

void UnixDatagramSignalSessionCoordinator::rollbackDescriptors() noexcept {
  (void)endpoint_.closeQuiescent();
  (void)receiver_.closeQuiescent();
  state_ = UnixDatagramSignalCoordinatorState::Faulted;
  saturatingIncrement(counters_.replacement_rollbacks);
}

UnixDatagramSignalCoordinatorResult
UnixDatagramSignalSessionCoordinator::result(
    const UnixDatagramSignalCoordinatorStatus status,
    const SignalTransportPumpStatus pump_status) const noexcept {
  return {status,
          state_,
          pump_status,
          session_id_,
          transport_generation_,
          output_epoch_,
          archive_receipt_.archive_id};
}

void UnixDatagramSignalSessionCoordinator::saturatingIncrement(
    std::uint64_t &value) noexcept {
  if (value != std::numeric_limits<std::uint64_t>::max()) {
    ++value;
  }
}

} // namespace kinetic::signal
