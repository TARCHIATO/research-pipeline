#include "kinetic/signal/SignalQuarantineOfflineReplaySupervisor.h"

#include <limits>

namespace kinetic::signal {
namespace {

bool commandMatchesActivationInputs(
    const SignalQuarantineOfflineReplayCommand &command,
    const SignalQuarantineReplayPolicy &policy,
    const SignalQuarantineOfflineReplaySessionConfig &session_config) noexcept {
  return command.policy_generation == policy.generation &&
         command.policy_id == policy.policy_id &&
         command.maximum_ttl_ns == policy.maximum_ttl_ns &&
         command.session_generation == session_config.generation &&
         command.session_id == session_config.session_id &&
         command.target_run_id == session_config.target_run_id &&
         command.maximum_entries == session_config.maximum_entries;
}

} // namespace

SignalQuarantineOfflineReplaySupervisorResult
SignalQuarantineOfflineReplaySupervisor::activate(
    const SignalQuarantineOfflineReplayCommand &command,
    const SignalQuarantineReplayPolicy &policy,
    const SignalQuarantineOfflineReplaySessionConfig &session_config) noexcept {
  saturatingIncrement(counters_.activation_attempts);
  if (state_ == SignalQuarantineOfflineReplaySupervisorState::Faulted) {
    return result(SignalQuarantineOfflineReplaySupervisorStatus::Faulted);
  }
  if (!validateSignalQuarantineOfflineReplayCommand(command)) {
    saturatingIncrement(counters_.command_rejections);
    return result(
        SignalQuarantineOfflineReplaySupervisorStatus::InvalidCommand);
  }
  if (command.operation !=
      SignalQuarantineOfflineReplayCommandOperation::Activate) {
    saturatingIncrement(counters_.command_rejections);
    return result(
        SignalQuarantineOfflineReplaySupervisorStatus::OperationMismatch);
  }
  if (command.command_sequence <= last_command_sequence_) {
    saturatingIncrement(counters_.command_rejections);
    return result(
        SignalQuarantineOfflineReplaySupervisorStatus::CommandSequenceRejected);
  }
  if (state_ == SignalQuarantineOfflineReplaySupervisorState::Active) {
    return result(
        SignalQuarantineOfflineReplaySupervisorStatus::SupervisorActive);
  }
  if (state_ != SignalQuarantineOfflineReplaySupervisorState::Unconfigured &&
      command.supervisor_generation <= supervisor_generation_) {
    return result(SignalQuarantineOfflineReplaySupervisorStatus::
                      SupervisorGenerationRejected);
  }
  if (!validateSignalQuarantineReplayPolicy(policy)) {
    return result(SignalQuarantineOfflineReplaySupervisorStatus::InvalidPolicy);
  }
  if (!validateSignalQuarantineOfflineReplaySessionConfig(session_config)) {
    return result(
        SignalQuarantineOfflineReplaySupervisorStatus::InvalidSessionConfig);
  }
  if (!commandMatchesActivationInputs(command, policy, session_config)) {
    saturatingIncrement(counters_.identity_rejections);
    return result(
        SignalQuarantineOfflineReplaySupervisorStatus::IdentityMismatch);
  }
  if (state_ != SignalQuarantineOfflineReplaySupervisorState::Unconfigured &&
      policy.generation <= policy_.generation) {
    return result(SignalQuarantineOfflineReplaySupervisorStatus::
                      PolicyGenerationRejected);
  }
  if (state_ != SignalQuarantineOfflineReplaySupervisorState::Unconfigured &&
      (session_config.generation <= session_config_.generation ||
       session_config.session_id <= session_config_.session_id)) {
    return result(SignalQuarantineOfflineReplaySupervisorStatus::
                      SessionGenerationRejected);
  }

  const SignalQuarantineReplayAuthorizationResult policy_result =
      authorization_gate_.activatePolicyQuiescent(policy);
  if (policy_result.status !=
      SignalQuarantineReplayAuthorizationStatus::PolicyActivated) {
    latchFault();
    return result(SignalQuarantineOfflineReplaySupervisorStatus::Faulted,
                  SignalQuarantineReplaySelectionStatus::InvalidAuditSummary,
                  policy_result.status);
  }
  const SignalQuarantineOfflineReplaySessionResult session_result =
      session_.activateQuiescent(session_config);
  if (session_result.status !=
      SignalQuarantineOfflineReplaySessionStatus::Activated) {
    latchFault();
    return result(SignalQuarantineOfflineReplaySupervisorStatus::Faulted,
                  SignalQuarantineReplaySelectionStatus::InvalidAuditSummary,
                  policy_result.status, session_result.status);
  }

  policy_ = policy;
  session_config_ = session_config;
  supervisor_generation_ = command.supervisor_generation;
  last_command_sequence_ = command.command_sequence;
  state_ = SignalQuarantineOfflineReplaySupervisorState::Active;
  saturatingIncrement(counters_.activations);
  return result(SignalQuarantineOfflineReplaySupervisorStatus::Activated,
                SignalQuarantineReplaySelectionStatus::InvalidAuditSummary,
                policy_result.status, session_result.status);
}

SignalQuarantineOfflineReplaySupervisorResult
SignalQuarantineOfflineReplaySupervisor::executeCertifiedRecord(
    const SignalQuarantineOfflineReplayCommand &command,
    const SignalQuarantineArchiveAuditSummary &audit,
    const SignalQuarantineArchiveRecord &record) noexcept {
  saturatingIncrement(counters_.execution_attempts);
  if (state_ == SignalQuarantineOfflineReplaySupervisorState::Faulted) {
    return result(SignalQuarantineOfflineReplaySupervisorStatus::Faulted);
  }
  if (!validateSignalQuarantineOfflineReplayCommand(command)) {
    saturatingIncrement(counters_.command_rejections);
    return result(
        SignalQuarantineOfflineReplaySupervisorStatus::InvalidCommand);
  }
  if (command.operation !=
      SignalQuarantineOfflineReplayCommandOperation::ExecuteCertifiedRecord) {
    saturatingIncrement(counters_.command_rejections);
    return result(
        SignalQuarantineOfflineReplaySupervisorStatus::OperationMismatch);
  }
  if (state_ != SignalQuarantineOfflineReplaySupervisorState::Active) {
    return result(SignalQuarantineOfflineReplaySupervisorStatus::NotActive);
  }
  if (command.command_sequence <= last_command_sequence_) {
    saturatingIncrement(counters_.command_rejections);
    return result(
        SignalQuarantineOfflineReplaySupervisorStatus::CommandSequenceRejected);
  }
  if (!commandIdentityMatches(command)) {
    saturatingIncrement(counters_.identity_rejections);
    return result(
        SignalQuarantineOfflineReplaySupervisorStatus::IdentityMismatch);
  }
  if (command.expires_at_ns - command.issued_at_ns > policy_.maximum_ttl_ns) {
    return result(SignalQuarantineOfflineReplaySupervisorStatus::
                      AuthorizationWindowRejected);
  }
  if (!validateSignalQuarantineArchiveAuditSummary(audit)) {
    saturatingIncrement(counters_.audit_rejections);
    return result(
        SignalQuarantineOfflineReplaySupervisorStatus::InvalidAuditSummary);
  }
  if (command.scanner_generation != audit.scanner_generation ||
      command.audit_certificate_checksum != audit.certificate_checksum) {
    saturatingIncrement(counters_.audit_rejections);
    return result(
        SignalQuarantineOfflineReplaySupervisorStatus::AuditBindingMismatch);
  }
  if (command.record_index >= audit.accepted_records ||
      command.record_index == std::numeric_limits<std::uint64_t>::max() ||
      record.receipt.archive_id != command.record_index + 1U) {
    saturatingIncrement(counters_.audit_rejections);
    return result(
        SignalQuarantineOfflineReplaySupervisorStatus::RecordIndexRejected);
  }
  if (session_.size() >= session_config_.maximum_entries) {
    saturatingIncrement(counters_.capacity_rejections);
    return result(
        SignalQuarantineOfflineReplaySupervisorStatus::TranscriptFull);
  }

  const SignalQuarantineReplaySelectionResult selected = selector_.select(
      audit, command.scanner_generation, command.record_index, record);
  if (!selected.selected()) {
    return result(
        SignalQuarantineOfflineReplaySupervisorStatus::CandidateRejected,
        selected.status);
  }
  const SignalQuarantineReplayAuthorizationResult issued =
      authorization_gate_.issue(selected.candidate, command.command_sequence,
                                command.target_run_id, command.issued_at_ns,
                                command.expires_at_ns);
  if (issued.status !=
      SignalQuarantineReplayAuthorizationStatus::AuthorizationIssued) {
    latchFault();
    return result(SignalQuarantineOfflineReplaySupervisorStatus::Faulted,
                  selected.status, issued.status);
  }
  const SignalQuarantineReplayAuthorizationResult claimed =
      authorization_gate_.claim(selected.candidate, issued.authorization,
                                command.claim_at_ns);
  if (claimed.status !=
      SignalQuarantineReplayAuthorizationStatus::PermitClaimed) {
    latchFault();
    return result(SignalQuarantineOfflineReplaySupervisorStatus::Faulted,
                  selected.status, claimed.status);
  }
  const SignalQuarantineOfflineReplaySessionResult executed = session_.execute(
      policy_, selected.candidate, claimed.authorization, claimed.permit);
  if (executed.status != SignalQuarantineOfflineReplaySessionStatus::Executed) {
    latchFault();
    return result(SignalQuarantineOfflineReplaySupervisorStatus::Faulted,
                  selected.status, claimed.status, executed.status);
  }

  last_command_sequence_ = command.command_sequence;
  saturatingIncrement(counters_.executions);
  return result(SignalQuarantineOfflineReplaySupervisorStatus::Executed,
                selected.status, claimed.status, executed.status,
                executed.outcome, executed.entry);
}

SignalQuarantineOfflineReplaySupervisorResult
SignalQuarantineOfflineReplaySupervisor::seal(
    const SignalQuarantineOfflineReplayCommand &command) noexcept {
  saturatingIncrement(counters_.seal_attempts);
  if (state_ == SignalQuarantineOfflineReplaySupervisorState::Faulted) {
    return result(SignalQuarantineOfflineReplaySupervisorStatus::Faulted);
  }
  if (!validateSignalQuarantineOfflineReplayCommand(command)) {
    saturatingIncrement(counters_.command_rejections);
    return result(
        SignalQuarantineOfflineReplaySupervisorStatus::InvalidCommand);
  }
  if (command.operation !=
      SignalQuarantineOfflineReplayCommandOperation::Seal) {
    saturatingIncrement(counters_.command_rejections);
    return result(
        SignalQuarantineOfflineReplaySupervisorStatus::OperationMismatch);
  }
  if (state_ != SignalQuarantineOfflineReplaySupervisorState::Active) {
    return result(SignalQuarantineOfflineReplaySupervisorStatus::NotActive);
  }
  if (command.command_sequence <= last_command_sequence_) {
    saturatingIncrement(counters_.command_rejections);
    return result(
        SignalQuarantineOfflineReplaySupervisorStatus::CommandSequenceRejected);
  }
  if (!commandIdentityMatches(command)) {
    saturatingIncrement(counters_.identity_rejections);
    return result(
        SignalQuarantineOfflineReplaySupervisorStatus::IdentityMismatch);
  }

  const SignalQuarantineOfflineReplaySessionResult sealed = session_.seal();
  if (sealed.status ==
      SignalQuarantineOfflineReplaySessionStatus::EmptyTranscript) {
    return result(
        SignalQuarantineOfflineReplaySupervisorStatus::SessionRejected,
        SignalQuarantineReplaySelectionStatus::InvalidAuditSummary,
        SignalQuarantineReplayAuthorizationStatus::NotConfigured,
        sealed.status);
  }
  if (sealed.status != SignalQuarantineOfflineReplaySessionStatus::Sealed) {
    latchFault();
    return result(SignalQuarantineOfflineReplaySupervisorStatus::Faulted,
                  SignalQuarantineReplaySelectionStatus::InvalidAuditSummary,
                  SignalQuarantineReplayAuthorizationStatus::NotConfigured,
                  sealed.status);
  }

  last_command_sequence_ = command.command_sequence;
  state_ = SignalQuarantineOfflineReplaySupervisorState::Sealed;
  saturatingIncrement(counters_.seals);
  return result(SignalQuarantineOfflineReplaySupervisorStatus::Sealed,
                SignalQuarantineReplaySelectionStatus::InvalidAuditSummary,
                SignalQuarantineReplayAuthorizationStatus::NotConfigured,
                sealed.status, {}, {}, sealed.summary);
}

bool SignalQuarantineOfflineReplaySupervisor::commandIdentityMatches(
    const SignalQuarantineOfflineReplayCommand &command) const noexcept {
  return command.supervisor_generation == supervisor_generation_ &&
         command.session_generation == session_config_.generation &&
         command.session_id == session_config_.session_id &&
         command.target_run_id == session_config_.target_run_id &&
         command.policy_generation == policy_.generation &&
         command.policy_id == policy_.policy_id;
}

SignalQuarantineOfflineReplaySupervisorResult
SignalQuarantineOfflineReplaySupervisor::result(
    const SignalQuarantineOfflineReplaySupervisorStatus status,
    const SignalQuarantineReplaySelectionStatus selection_status,
    const SignalQuarantineReplayAuthorizationStatus authorization_status,
    const SignalQuarantineOfflineReplaySessionStatus session_status,
    const SignalQuarantineOfflineReplayOutcome &outcome,
    const SignalQuarantineOfflineReplayTranscriptEntry &entry,
    const SignalQuarantineOfflineReplayTranscriptSummary &summary)
    const noexcept {
  return {status,         selection_status, authorization_status,
          session_status, outcome,          entry,
          summary};
}

void SignalQuarantineOfflineReplaySupervisor::latchFault() noexcept {
  state_ = SignalQuarantineOfflineReplaySupervisorState::Faulted;
  saturatingIncrement(counters_.internal_faults);
}

void SignalQuarantineOfflineReplaySupervisor::saturatingIncrement(
    std::uint64_t &value) noexcept {
  if (value != std::numeric_limits<std::uint64_t>::max()) {
    ++value;
  }
}

} // namespace kinetic::signal
