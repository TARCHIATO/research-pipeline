#pragma once

#include "kinetic/signal/PosixSignalQuarantineArchive.h"
#include "kinetic/signal/UnixDatagramSignalSessionBinding.h"

#include <cstdint>
#include <limits>

namespace kinetic::signal {

enum class UnixDatagramSignalCoordinatorState : std::uint8_t {
  Quiescent = 0,
  Running = 1,
  Draining = 2,
  Faulted = 3,
};

enum class UnixDatagramSignalCoordinatorStatus : std::uint8_t {
  Activated = 0,
  StopRequested = 1,
  StopProgress = 2,
  Stopped = 3,
  TransportReplaced = 4,
  InvalidState = 5,
  ComponentMismatch = 6,
  ReceiverStartRejected = 7,
  SenderStartRejected = 8,
  DrainRejected = 9,
  RuntimeFaulted = 10,
  ReceiverStopRejected = 11,
  SessionEndRejected = 12,
  DescriptorReplacementRejected = 13,
  PumpRecoveryRejected = 14,
  GenerationExhausted = 15,
  PendingFrameRejected = 16,
  RecoveryEpochAuthorized = 17,
  RecoveryEpochRejected = 18,
  RecoveryContractMismatch = 19,
  QuarantineArchivedAndReleased = 20,
  ArchiveRejected = 21,
  QuarantineReleaseRejected = 22,
};

struct UnixDatagramSignalCoordinatorResult final {
  UnixDatagramSignalCoordinatorStatus status{
      UnixDatagramSignalCoordinatorStatus::InvalidState};
  UnixDatagramSignalCoordinatorState state{
      UnixDatagramSignalCoordinatorState::Quiescent};
  SignalTransportPumpStatus pump_status{SignalTransportPumpStatus::NotRunning};
  std::uint64_t session_id{};
  std::uint64_t transport_generation{};
  std::uint64_t output_epoch{};
  std::uint64_t archive_id{};

  [[nodiscard]] bool accepted() const noexcept {
    return status == UnixDatagramSignalCoordinatorStatus::Activated ||
           status == UnixDatagramSignalCoordinatorStatus::StopRequested ||
           status == UnixDatagramSignalCoordinatorStatus::StopProgress ||
           status == UnixDatagramSignalCoordinatorStatus::Stopped ||
           status == UnixDatagramSignalCoordinatorStatus::TransportReplaced ||
           status ==
               UnixDatagramSignalCoordinatorStatus::RecoveryEpochAuthorized ||
           status == UnixDatagramSignalCoordinatorStatus::
                         QuarantineArchivedAndReleased;
  }
};

struct UnixDatagramSignalCoordinatorCounters final {
  std::uint64_t activation_attempts{};
  std::uint64_t activations{};
  std::uint64_t activation_rollbacks{};
  std::uint64_t stop_requests{};
  std::uint64_t stop_advances{};
  std::uint64_t stops{};
  std::uint64_t runtime_faults{};
  std::uint64_t replacement_attempts{};
  std::uint64_t replacements{};
  std::uint64_t replacement_rollbacks{};
  std::uint64_t recovery_epoch_authorizations{};
  std::uint64_t quarantined_frames{};
  std::uint64_t recovery_contract_rejections{};
  std::uint64_t archive_attempts{};
  std::uint64_t archives_released{};
  std::uint64_t archive_rejections{};
  std::uint64_t rejections{};
};

// Single supervisor-thread coordinator. Data-plane polling and pumping remain
// external and bounded to one operation per call.
class UnixDatagramSignalSessionCoordinator final {
public:
  UnixDatagramSignalSessionCoordinator(SignalSessionSender &sender_session,
                                       SignalSessionReceiver &receiver_session,
                                       UnixDatagramSignalEndpoint &endpoint,
                                       UnixDatagramSignalReceiver &receiver,
                                       SignalTransportPump &pump) noexcept
      : sender_session_(sender_session), receiver_session_(receiver_session),
        endpoint_(endpoint), receiver_(receiver), pump_(pump) {}

  [[nodiscard]] UnixDatagramSignalCoordinatorResult activate() noexcept;
  [[nodiscard]] UnixDatagramSignalCoordinatorResult requestStop() noexcept;

  template <std::size_t WireCapacity>
  [[nodiscard]] UnixDatagramSignalCoordinatorResult
  advanceStop(SignalWireAdapter<WireCapacity> &adapter) noexcept {
    saturatingIncrement(counters_.stop_advances);
    if (state_ != UnixDatagramSignalCoordinatorState::Draining) {
      saturatingIncrement(counters_.rejections);
      return result(UnixDatagramSignalCoordinatorStatus::InvalidState,
                    SignalTransportPumpStatus::InvalidTransition);
    }
    const SignalTransportPumpResult pumped = pump_.pumpOne(adapter);
    if (pumped.status == SignalTransportPumpStatus::Sent ||
        pumped.status == SignalTransportPumpStatus::Backpressure) {
      return result(UnixDatagramSignalCoordinatorStatus::StopProgress,
                    pumped.status);
    }
    if (pumped.status == SignalTransportPumpStatus::DrainComplete) {
      return completeStop(pumped.status);
    }
    return failRuntime(UnixDatagramSignalCoordinatorStatus::RuntimeFaulted,
                       pumped.status);
  }

  [[nodiscard]] UnixDatagramSignalCoordinatorResult
  replaceTransportQuiescent(int sender_descriptor,
                            int receiver_descriptor) noexcept;
  [[nodiscard]] UnixDatagramSignalCoordinatorResult
  authorizeFaultRecovery(std::uint64_t next_output_epoch) noexcept;
  [[nodiscard]] UnixDatagramSignalCoordinatorResult
  archiveAndReleaseQuarantine(PosixSignalQuarantineArchive &archive) noexcept;

  [[nodiscard]] UnixDatagramSignalCoordinatorState state() const noexcept {
    return state_;
  }
  [[nodiscard]] const UnixDatagramSignalCoordinatorCounters &
  counters() const noexcept {
    return counters_;
  }

private:
  [[nodiscard]] UnixDatagramSignalCoordinatorResult
  completeStop(SignalTransportPumpStatus pump_status) noexcept;
  [[nodiscard]] UnixDatagramSignalCoordinatorResult
  failRuntime(UnixDatagramSignalCoordinatorStatus status,
              SignalTransportPumpStatus pump_status) noexcept;
  void rollbackActivation() noexcept;
  void rollbackDescriptors() noexcept;
  [[nodiscard]] UnixDatagramSignalCoordinatorResult
  result(UnixDatagramSignalCoordinatorStatus status,
         SignalTransportPumpStatus pump_status) const noexcept;
  static void saturatingIncrement(std::uint64_t &value) noexcept;

  SignalSessionSender &sender_session_;
  SignalSessionReceiver &receiver_session_;
  UnixDatagramSignalEndpoint &endpoint_;
  UnixDatagramSignalReceiver &receiver_;
  SignalTransportPump &pump_;
  UnixDatagramSignalCoordinatorCounters counters_{};
  SignalQuarantineArchiveRequest quarantine_request_{};
  SignalQuarantineArchiveReceipt archive_receipt_{};
  std::uint64_t session_id_{};
  std::uint64_t transport_generation_{};
  std::uint64_t output_epoch_{};
  std::uint64_t required_recovery_epoch_{};
  std::uint64_t quarantine_sequence_{};
  UnixDatagramSignalCoordinatorState state_{
      UnixDatagramSignalCoordinatorState::Quiescent};
};

} // namespace kinetic::signal
