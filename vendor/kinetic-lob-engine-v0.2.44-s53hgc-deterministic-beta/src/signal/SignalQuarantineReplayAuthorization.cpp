#include "kinetic/signal/SignalQuarantineReplayAuthorization.h"

#include <cstddef>
#include <limits>

namespace kinetic::signal {
namespace {

constexpr std::uint64_t kFnvOffset = 14'695'981'039'346'656'037ULL;
constexpr std::uint64_t kFnvPrime = 1'099'511'628'211ULL;

template <typename Value>
void hashValue(std::uint64_t &hash, Value value) noexcept {
  for (std::size_t index = 0U; index < sizeof(Value); ++index) {
    hash ^= static_cast<std::uint8_t>(value & static_cast<Value>(0xFFU));
    hash *= kFnvPrime;
    value >>= 8U;
  }
}

void hashFrame(std::uint64_t &hash, const SignalWireFrame &frame) noexcept {
  for (const std::byte byte : frame) {
    hash ^= std::to_integer<std::uint8_t>(byte);
    hash *= kFnvPrime;
  }
}

} // namespace

SignalQuarantineReplayPolicy
makeSignalQuarantineReplayPolicy(const std::uint64_t generation,
                                 const std::uint64_t policy_id,
                                 const std::uint64_t maximum_ttl_ns) noexcept {
  SignalQuarantineReplayPolicy policy{};
  policy.generation = generation;
  policy.policy_id = policy_id;
  policy.maximum_ttl_ns = maximum_ttl_ns;
  policy.checksum = signalQuarantineReplayPolicyChecksum(policy);
  return policy;
}

std::uint64_t signalQuarantineReplayPolicyChecksum(
    const SignalQuarantineReplayPolicy &policy) noexcept {
  std::uint64_t hash = kFnvOffset;
  hashValue(hash, policy.generation);
  hashValue(hash, policy.policy_id);
  hashValue(hash, policy.maximum_ttl_ns);
  hashValue(hash, static_cast<std::uint32_t>(policy.purpose));
  hashValue(hash, policy.reserved);
  return hash;
}

bool validateSignalQuarantineReplayPolicy(
    const SignalQuarantineReplayPolicy &policy) noexcept {
  return policy.generation != 0U && policy.policy_id != 0U &&
         policy.maximum_ttl_ns != 0U &&
         policy.purpose ==
             SignalQuarantineReplayPurpose::OfflineDeterministicValidation &&
         policy.reserved == 0U && policy.checksum != 0U &&
         policy.checksum == signalQuarantineReplayPolicyChecksum(policy);
}

std::uint64_t signalQuarantineReplayAuthorizationChecksum(
    const SignalQuarantineReplayAuthorization &authorization) noexcept {
  std::uint64_t hash = kFnvOffset;
  hashValue(hash, authorization.version);
  hashValue(hash, authorization.reserved);
  hashValue(hash, static_cast<std::uint32_t>(authorization.purpose));
  hashValue(hash, authorization.authorization_sequence);
  hashValue(hash, authorization.policy_generation);
  hashValue(hash, authorization.policy_id);
  hashValue(hash, authorization.command_id);
  hashValue(hash, authorization.target_run_id);
  hashValue(hash, authorization.candidate_sequence);
  hashValue(hash, authorization.candidate_checksum);
  hashValue(hash, authorization.scanner_generation);
  hashValue(hash, authorization.audit_certificate_checksum);
  hashValue(hash, authorization.record_index);
  hashValue(hash, authorization.archive_id);
  hashValue(hash, authorization.recovery_output_epoch);
  hashValue(hash, authorization.issued_at_ns);
  hashValue(hash, authorization.expires_at_ns);
  return hash;
}

bool validateSignalQuarantineReplayAuthorization(
    const SignalQuarantineReplayPolicy &policy,
    const SignalQuarantineReplayCandidate &candidate,
    const SignalQuarantineReplayAuthorization &authorization) noexcept {
  return validateSignalQuarantineReplayPolicy(policy) &&
         validateSignalQuarantineReplayCandidate(candidate) &&
         authorization.version == kSignalQuarantineReplayAuthorizationVersion &&
         authorization.reserved == 0U &&
         authorization.purpose == policy.purpose &&
         authorization.authorization_sequence != 0U &&
         authorization.policy_generation == policy.generation &&
         authorization.policy_id == policy.policy_id &&
         authorization.command_id != 0U && authorization.target_run_id != 0U &&
         authorization.candidate_sequence == candidate.candidate_sequence &&
         authorization.candidate_checksum == candidate.checksum &&
         authorization.scanner_generation == candidate.scanner_generation &&
         authorization.audit_certificate_checksum ==
             candidate.audit_certificate_checksum &&
         authorization.record_index == candidate.record_index &&
         authorization.archive_id == candidate.archive_id &&
         authorization.recovery_output_epoch ==
             candidate.recovery_output_epoch &&
         authorization.issued_at_ns != 0U &&
         authorization.expires_at_ns > authorization.issued_at_ns &&
         authorization.expires_at_ns - authorization.issued_at_ns <=
             policy.maximum_ttl_ns &&
         authorization.checksum != 0U &&
         authorization.checksum ==
             signalQuarantineReplayAuthorizationChecksum(authorization);
}

std::uint64_t signalQuarantineReplayPermitChecksum(
    const SignalQuarantineReplayPermit &permit) noexcept {
  std::uint64_t hash = kFnvOffset;
  hashValue(hash, permit.authorization_sequence);
  hashValue(hash, permit.authorization_checksum);
  hashValue(hash, permit.policy_generation);
  hashValue(hash, permit.command_id);
  hashValue(hash, permit.target_run_id);
  hashValue(hash, permit.candidate_checksum);
  hashValue(hash, permit.recovery_output_epoch);
  hashFrame(hash, permit.frame);
  return hash;
}

bool validateSignalQuarantineReplayPermit(
    const SignalQuarantineReplayAuthorization &authorization,
    const SignalQuarantineReplayCandidate &candidate,
    const SignalQuarantineReplayPermit &permit) noexcept {
  return permit.authorization_sequence ==
             authorization.authorization_sequence &&
         permit.authorization_checksum == authorization.checksum &&
         permit.policy_generation == authorization.policy_generation &&
         permit.command_id == authorization.command_id &&
         permit.target_run_id == authorization.target_run_id &&
         permit.candidate_checksum == candidate.checksum &&
         permit.recovery_output_epoch == candidate.recovery_output_epoch &&
         permit.frame == candidate.frame && permit.checksum != 0U &&
         permit.checksum == signalQuarantineReplayPermitChecksum(permit);
}

SignalQuarantineReplayAuthorizationResult
SignalQuarantineReplayAuthorizationGate::activatePolicyQuiescent(
    const SignalQuarantineReplayPolicy &policy) noexcept {
  saturatingIncrement(counters_.policy_attempts);
  if (!validateSignalQuarantineReplayPolicy(policy)) {
    saturatingIncrement(counters_.policy_rejections);
    return result(SignalQuarantineReplayAuthorizationStatus::InvalidPolicy);
  }
  if (state_ == SignalQuarantineReplayAuthorizationState::Issued) {
    saturatingIncrement(counters_.policy_rejections);
    return result(
        SignalQuarantineReplayAuthorizationStatus::AuthorizationPending);
  }
  if (state_ != SignalQuarantineReplayAuthorizationState::Unconfigured &&
      policy.generation <= policy_.generation) {
    saturatingIncrement(counters_.policy_rejections);
    return result(
        SignalQuarantineReplayAuthorizationStatus::PolicyGenerationRejected);
  }
  policy_ = policy;
  issued_ = {};
  state_ = SignalQuarantineReplayAuthorizationState::Ready;
  saturatingIncrement(counters_.policies_activated);
  return result(SignalQuarantineReplayAuthorizationStatus::PolicyActivated);
}

SignalQuarantineReplayAuthorizationResult
SignalQuarantineReplayAuthorizationGate::issue(
    const SignalQuarantineReplayCandidate &candidate,
    const std::uint64_t command_id, const std::uint64_t target_run_id,
    const std::uint64_t now_ns, const std::uint64_t expires_at_ns) noexcept {
  saturatingIncrement(counters_.issue_attempts);
  if (state_ == SignalQuarantineReplayAuthorizationState::Unconfigured) {
    saturatingIncrement(counters_.issue_rejections);
    return result(SignalQuarantineReplayAuthorizationStatus::NotConfigured);
  }
  if (state_ == SignalQuarantineReplayAuthorizationState::Issued) {
    saturatingIncrement(counters_.issue_rejections);
    return result(
        SignalQuarantineReplayAuthorizationStatus::AuthorizationPending,
        issued_);
  }
  if (!validateSignalQuarantineReplayCandidate(candidate)) {
    saturatingIncrement(counters_.issue_rejections);
    return result(SignalQuarantineReplayAuthorizationStatus::InvalidCandidate);
  }
  if (command_id == 0U || target_run_id == 0U || now_ns == 0U ||
      expires_at_ns <= now_ns ||
      expires_at_ns - now_ns > policy_.maximum_ttl_ns) {
    saturatingIncrement(counters_.issue_rejections);
    return result(SignalQuarantineReplayAuthorizationStatus::InvalidRequest);
  }
  if (command_id <= last_command_id_) {
    saturatingIncrement(counters_.issue_rejections);
    return result(SignalQuarantineReplayAuthorizationStatus::CommandIdRejected);
  }
  if (next_authorization_sequence_ ==
      std::numeric_limits<std::uint64_t>::max()) {
    saturatingIncrement(counters_.issue_rejections);
    return result(SignalQuarantineReplayAuthorizationStatus::
                      AuthorizationSequenceExhausted);
  }

  SignalQuarantineReplayAuthorization authorization{};
  authorization.purpose = policy_.purpose;
  authorization.authorization_sequence = next_authorization_sequence_;
  authorization.policy_generation = policy_.generation;
  authorization.policy_id = policy_.policy_id;
  authorization.command_id = command_id;
  authorization.target_run_id = target_run_id;
  authorization.candidate_sequence = candidate.candidate_sequence;
  authorization.candidate_checksum = candidate.checksum;
  authorization.scanner_generation = candidate.scanner_generation;
  authorization.audit_certificate_checksum =
      candidate.audit_certificate_checksum;
  authorization.record_index = candidate.record_index;
  authorization.archive_id = candidate.archive_id;
  authorization.recovery_output_epoch = candidate.recovery_output_epoch;
  authorization.issued_at_ns = now_ns;
  authorization.expires_at_ns = expires_at_ns;
  authorization.checksum =
      signalQuarantineReplayAuthorizationChecksum(authorization);
  if (!validateSignalQuarantineReplayAuthorization(policy_, candidate,
                                                   authorization)) {
    saturatingIncrement(counters_.issue_rejections);
    return result(SignalQuarantineReplayAuthorizationStatus::InvalidRequest);
  }

  issued_ = authorization;
  last_command_id_ = command_id;
  ++next_authorization_sequence_;
  state_ = SignalQuarantineReplayAuthorizationState::Issued;
  saturatingIncrement(counters_.authorizations_issued);
  return result(SignalQuarantineReplayAuthorizationStatus::AuthorizationIssued,
                authorization);
}

SignalQuarantineReplayAuthorizationResult
SignalQuarantineReplayAuthorizationGate::claim(
    const SignalQuarantineReplayCandidate &candidate,
    const SignalQuarantineReplayAuthorization &authorization,
    const std::uint64_t now_ns) noexcept {
  saturatingIncrement(counters_.claim_attempts);
  if (state_ != SignalQuarantineReplayAuthorizationState::Issued) {
    saturatingIncrement(counters_.claim_rejections);
    return result(
        SignalQuarantineReplayAuthorizationStatus::NoAuthorizationPending);
  }
  if (!validateSignalQuarantineReplayAuthorization(policy_, candidate,
                                                   authorization) ||
      authorization.checksum != issued_.checksum) {
    saturatingIncrement(counters_.claim_rejections);
    return result(
        SignalQuarantineReplayAuthorizationStatus::AuthorizationMismatch,
        issued_);
  }
  if (now_ns < authorization.issued_at_ns) {
    saturatingIncrement(counters_.claim_rejections);
    return result(SignalQuarantineReplayAuthorizationStatus::NotYetValid,
                  issued_);
  }
  if (now_ns > authorization.expires_at_ns) {
    state_ = SignalQuarantineReplayAuthorizationState::Claimed;
    saturatingIncrement(counters_.claim_rejections);
    saturatingIncrement(counters_.expirations);
    return result(SignalQuarantineReplayAuthorizationStatus::Expired, issued_);
  }

  SignalQuarantineReplayPermit permit{};
  permit.authorization_sequence = authorization.authorization_sequence;
  permit.authorization_checksum = authorization.checksum;
  permit.policy_generation = authorization.policy_generation;
  permit.command_id = authorization.command_id;
  permit.target_run_id = authorization.target_run_id;
  permit.candidate_checksum = candidate.checksum;
  permit.recovery_output_epoch = candidate.recovery_output_epoch;
  permit.frame = candidate.frame;
  permit.checksum = signalQuarantineReplayPermitChecksum(permit);
  if (!validateSignalQuarantineReplayPermit(authorization, candidate, permit)) {
    saturatingIncrement(counters_.claim_rejections);
    return result(SignalQuarantineReplayAuthorizationStatus::PermitRejected,
                  issued_);
  }

  state_ = SignalQuarantineReplayAuthorizationState::Claimed;
  saturatingIncrement(counters_.permits_claimed);
  return result(SignalQuarantineReplayAuthorizationStatus::PermitClaimed,
                authorization, permit);
}

SignalQuarantineReplayAuthorizationResult
SignalQuarantineReplayAuthorizationGate::result(
    const SignalQuarantineReplayAuthorizationStatus status,
    const SignalQuarantineReplayAuthorization &authorization,
    const SignalQuarantineReplayPermit &permit) const noexcept {
  return {status, authorization, permit};
}

void SignalQuarantineReplayAuthorizationGate::saturatingIncrement(
    std::uint64_t &value) noexcept {
  if (value != std::numeric_limits<std::uint64_t>::max()) {
    ++value;
  }
}

} // namespace kinetic::signal
