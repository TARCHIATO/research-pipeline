#pragma once

#include "kinetic/signal/SignalQuarantineReplayCandidate.h"

#include <cstdint>

namespace kinetic::signal {

inline constexpr std::uint16_t kSignalQuarantineReplayAuthorizationVersion = 1U;

enum class SignalQuarantineReplayPurpose : std::uint32_t {
  OfflineDeterministicValidation = 1U,
};

struct SignalQuarantineReplayPolicy final {
  std::uint64_t generation{};
  std::uint64_t policy_id{};
  std::uint64_t maximum_ttl_ns{};
  SignalQuarantineReplayPurpose purpose{
      SignalQuarantineReplayPurpose::OfflineDeterministicValidation};
  std::uint32_t reserved{};
  std::uint64_t checksum{};
};

[[nodiscard]] SignalQuarantineReplayPolicy
makeSignalQuarantineReplayPolicy(std::uint64_t generation,
                                 std::uint64_t policy_id,
                                 std::uint64_t maximum_ttl_ns) noexcept;
[[nodiscard]] std::uint64_t signalQuarantineReplayPolicyChecksum(
    const SignalQuarantineReplayPolicy &policy) noexcept;
[[nodiscard]] bool validateSignalQuarantineReplayPolicy(
    const SignalQuarantineReplayPolicy &policy) noexcept;

struct SignalQuarantineReplayAuthorization final {
  std::uint16_t version{kSignalQuarantineReplayAuthorizationVersion};
  std::uint16_t reserved{};
  SignalQuarantineReplayPurpose purpose{
      SignalQuarantineReplayPurpose::OfflineDeterministicValidation};
  std::uint64_t authorization_sequence{};
  std::uint64_t policy_generation{};
  std::uint64_t policy_id{};
  std::uint64_t command_id{};
  std::uint64_t target_run_id{};
  std::uint64_t candidate_sequence{};
  std::uint64_t candidate_checksum{};
  std::uint64_t scanner_generation{};
  std::uint64_t audit_certificate_checksum{};
  std::uint64_t record_index{};
  std::uint64_t archive_id{};
  std::uint64_t recovery_output_epoch{};
  std::uint64_t issued_at_ns{};
  std::uint64_t expires_at_ns{};
  std::uint64_t checksum{};
};

[[nodiscard]] std::uint64_t signalQuarantineReplayAuthorizationChecksum(
    const SignalQuarantineReplayAuthorization &authorization) noexcept;
[[nodiscard]] bool validateSignalQuarantineReplayAuthorization(
    const SignalQuarantineReplayPolicy &policy,
    const SignalQuarantineReplayCandidate &candidate,
    const SignalQuarantineReplayAuthorization &authorization) noexcept;

struct SignalQuarantineReplayPermit final {
  std::uint64_t authorization_sequence{};
  std::uint64_t authorization_checksum{};
  std::uint64_t policy_generation{};
  std::uint64_t command_id{};
  std::uint64_t target_run_id{};
  std::uint64_t candidate_checksum{};
  std::uint64_t recovery_output_epoch{};
  SignalWireFrame frame{};
  std::uint64_t checksum{};
};

[[nodiscard]] std::uint64_t signalQuarantineReplayPermitChecksum(
    const SignalQuarantineReplayPermit &permit) noexcept;
[[nodiscard]] bool validateSignalQuarantineReplayPermit(
    const SignalQuarantineReplayAuthorization &authorization,
    const SignalQuarantineReplayCandidate &candidate,
    const SignalQuarantineReplayPermit &permit) noexcept;

enum class SignalQuarantineReplayAuthorizationState : std::uint8_t {
  Unconfigured = 0,
  Ready = 1,
  Issued = 2,
  Claimed = 3,
};

enum class SignalQuarantineReplayAuthorizationStatus : std::uint8_t {
  PolicyActivated = 0,
  AuthorizationIssued = 1,
  PermitClaimed = 2,
  NotConfigured = 3,
  InvalidPolicy = 4,
  PolicyGenerationRejected = 5,
  AuthorizationPending = 6,
  InvalidCandidate = 7,
  InvalidRequest = 8,
  CommandIdRejected = 9,
  AuthorizationSequenceExhausted = 10,
  NoAuthorizationPending = 11,
  AuthorizationMismatch = 12,
  NotYetValid = 13,
  Expired = 14,
  PermitRejected = 15,
};

struct SignalQuarantineReplayAuthorizationResult final {
  SignalQuarantineReplayAuthorizationStatus status{
      SignalQuarantineReplayAuthorizationStatus::NotConfigured};
  SignalQuarantineReplayAuthorization authorization{};
  SignalQuarantineReplayPermit permit{};

  [[nodiscard]] bool accepted() const noexcept {
    return status ==
               SignalQuarantineReplayAuthorizationStatus::PolicyActivated ||
           status ==
               SignalQuarantineReplayAuthorizationStatus::AuthorizationIssued ||
           status == SignalQuarantineReplayAuthorizationStatus::PermitClaimed;
  }
};

struct SignalQuarantineReplayAuthorizationCounters final {
  std::uint64_t policy_attempts{};
  std::uint64_t policies_activated{};
  std::uint64_t policy_rejections{};
  std::uint64_t issue_attempts{};
  std::uint64_t authorizations_issued{};
  std::uint64_t issue_rejections{};
  std::uint64_t claim_attempts{};
  std::uint64_t permits_claimed{};
  std::uint64_t claim_rejections{};
  std::uint64_t expirations{};
};

// Single-supervisor-thread, local policy gate. Claiming returns an inert value;
// this class has no execution callback or data-plane access.
class SignalQuarantineReplayAuthorizationGate final {
public:
  [[nodiscard]] SignalQuarantineReplayAuthorizationResult
  activatePolicyQuiescent(const SignalQuarantineReplayPolicy &policy) noexcept;
  [[nodiscard]] SignalQuarantineReplayAuthorizationResult
  issue(const SignalQuarantineReplayCandidate &candidate,
        std::uint64_t command_id, std::uint64_t target_run_id,
        std::uint64_t now_ns, std::uint64_t expires_at_ns) noexcept;
  [[nodiscard]] SignalQuarantineReplayAuthorizationResult
  claim(const SignalQuarantineReplayCandidate &candidate,
        const SignalQuarantineReplayAuthorization &authorization,
        std::uint64_t now_ns) noexcept;

  [[nodiscard]] SignalQuarantineReplayAuthorizationState
  state() const noexcept {
    return state_;
  }
  [[nodiscard]] const SignalQuarantineReplayPolicy &policy() const noexcept {
    return policy_;
  }
  [[nodiscard]] const SignalQuarantineReplayAuthorizationCounters &
  counters() const noexcept {
    return counters_;
  }

private:
  [[nodiscard]] SignalQuarantineReplayAuthorizationResult
  result(SignalQuarantineReplayAuthorizationStatus status,
         const SignalQuarantineReplayAuthorization &authorization = {},
         const SignalQuarantineReplayPermit &permit = {}) const noexcept;
  static void saturatingIncrement(std::uint64_t &value) noexcept;

  SignalQuarantineReplayPolicy policy_{};
  SignalQuarantineReplayAuthorization issued_{};
  SignalQuarantineReplayAuthorizationCounters counters_{};
  std::uint64_t next_authorization_sequence_{1U};
  std::uint64_t last_command_id_{};
  SignalQuarantineReplayAuthorizationState state_{
      SignalQuarantineReplayAuthorizationState::Unconfigured};
};

} // namespace kinetic::signal
