#pragma once

#include "kinetic/signal/SignalQuarantineOfflineReplayCommand.h"

#include <cstdint>

namespace kinetic::signal {

enum class SignalQuarantineOfflineReplaySupervisorState : std::uint8_t {
  Unconfigured = 0,
  Active = 1,
  Sealed = 2,
  Faulted = 3,
};

enum class SignalQuarantineOfflineReplaySupervisorStatus : std::uint8_t {
  Activated = 0,
  Executed = 1,
  Sealed = 2,
  InvalidCommand = 3,
  OperationMismatch = 4,
  CommandSequenceRejected = 5,
  SupervisorGenerationRejected = 6,
  SupervisorActive = 7,
  NotActive = 8,
  IdentityMismatch = 9,
  InvalidPolicy = 10,
  InvalidSessionConfig = 11,
  PolicyGenerationRejected = 12,
  SessionGenerationRejected = 13,
  InvalidAuditSummary = 14,
  AuditBindingMismatch = 15,
  RecordIndexRejected = 16,
  AuthorizationWindowRejected = 17,
  TranscriptFull = 18,
  CandidateRejected = 19,
  AuthorizationRejected = 20,
  SessionRejected = 21,
  Faulted = 22,
};

struct SignalQuarantineOfflineReplaySupervisorResult final {
  SignalQuarantineOfflineReplaySupervisorStatus status{
      SignalQuarantineOfflineReplaySupervisorStatus::InvalidCommand};
  SignalQuarantineReplaySelectionStatus selection_status{
      SignalQuarantineReplaySelectionStatus::InvalidAuditSummary};
  SignalQuarantineReplayAuthorizationStatus authorization_status{
      SignalQuarantineReplayAuthorizationStatus::NotConfigured};
  SignalQuarantineOfflineReplaySessionStatus session_status{
      SignalQuarantineOfflineReplaySessionStatus::NotActive};
  SignalQuarantineOfflineReplayOutcome outcome{};
  SignalQuarantineOfflineReplayTranscriptEntry entry{};
  SignalQuarantineOfflineReplayTranscriptSummary summary{};

  [[nodiscard]] bool accepted() const noexcept {
    return status == SignalQuarantineOfflineReplaySupervisorStatus::Activated ||
           status == SignalQuarantineOfflineReplaySupervisorStatus::Executed ||
           status == SignalQuarantineOfflineReplaySupervisorStatus::Sealed;
  }
};

struct SignalQuarantineOfflineReplaySupervisorCounters final {
  std::uint64_t activation_attempts{};
  std::uint64_t activations{};
  std::uint64_t execution_attempts{};
  std::uint64_t executions{};
  std::uint64_t seal_attempts{};
  std::uint64_t seals{};
  std::uint64_t command_rejections{};
  std::uint64_t identity_rejections{};
  std::uint64_t audit_rejections{};
  std::uint64_t capacity_rejections{};
  std::uint64_t internal_faults{};
};

// Single-owner control-plane orchestrator. It owns only allocation-free policy,
// authorization and transcript state; it owns no descriptor or live route.
class SignalQuarantineOfflineReplaySupervisor final {
public:
  [[nodiscard]] SignalQuarantineOfflineReplaySupervisorResult
  activate(const SignalQuarantineOfflineReplayCommand &command,
           const SignalQuarantineReplayPolicy &policy,
           const SignalQuarantineOfflineReplaySessionConfig
               &session_config) noexcept;
  [[nodiscard]] SignalQuarantineOfflineReplaySupervisorResult
  executeCertifiedRecord(const SignalQuarantineOfflineReplayCommand &command,
                         const SignalQuarantineArchiveAuditSummary &audit,
                         const SignalQuarantineArchiveRecord &record) noexcept;
  [[nodiscard]] SignalQuarantineOfflineReplaySupervisorResult
  seal(const SignalQuarantineOfflineReplayCommand &command) noexcept;

  [[nodiscard]] SignalQuarantineOfflineReplaySupervisorState
  state() const noexcept {
    return state_;
  }
  [[nodiscard]] std::uint64_t supervisorGeneration() const noexcept {
    return supervisor_generation_;
  }
  [[nodiscard]] std::uint64_t lastCommandSequence() const noexcept {
    return last_command_sequence_;
  }
  [[nodiscard]] const SignalQuarantineReplayPolicy &policy() const noexcept {
    return policy_;
  }
  [[nodiscard]] const SignalQuarantineOfflineReplaySessionConfig &
  sessionConfig() const noexcept {
    return session_config_;
  }
  [[nodiscard]] const SignalQuarantineOfflineReplaySession &
  session() const noexcept {
    return session_;
  }
  [[nodiscard]] const SignalQuarantineOfflineReplaySupervisorCounters &
  counters() const noexcept {
    return counters_;
  }

private:
  [[nodiscard]] bool commandIdentityMatches(
      const SignalQuarantineOfflineReplayCommand &command) const noexcept;
  [[nodiscard]] SignalQuarantineOfflineReplaySupervisorResult
  result(SignalQuarantineOfflineReplaySupervisorStatus status,
         SignalQuarantineReplaySelectionStatus selection_status =
             SignalQuarantineReplaySelectionStatus::InvalidAuditSummary,
         SignalQuarantineReplayAuthorizationStatus authorization_status =
             SignalQuarantineReplayAuthorizationStatus::NotConfigured,
         SignalQuarantineOfflineReplaySessionStatus session_status =
             SignalQuarantineOfflineReplaySessionStatus::NotActive,
         const SignalQuarantineOfflineReplayOutcome &outcome = {},
         const SignalQuarantineOfflineReplayTranscriptEntry &entry = {},
         const SignalQuarantineOfflineReplayTranscriptSummary &summary = {})
      const noexcept;
  void latchFault() noexcept;
  static void saturatingIncrement(std::uint64_t &value) noexcept;

  SignalQuarantineReplayCandidateSelector selector_{};
  SignalQuarantineReplayAuthorizationGate authorization_gate_{};
  SignalQuarantineOfflineReplaySession session_{};
  SignalQuarantineReplayPolicy policy_{};
  SignalQuarantineOfflineReplaySessionConfig session_config_{};
  SignalQuarantineOfflineReplaySupervisorCounters counters_{};
  std::uint64_t supervisor_generation_{};
  std::uint64_t last_command_sequence_{};
  SignalQuarantineOfflineReplaySupervisorState state_{
      SignalQuarantineOfflineReplaySupervisorState::Unconfigured};
};

} // namespace kinetic::signal
