#include "kinetic/signal/SignalQuarantineOfflineReplayCommand.h"

#include <cstddef>
#include <limits>

namespace kinetic::signal {
namespace {

constexpr std::uint64_t kFnvOffset = 14'695'981'039'346'656'037ULL;
constexpr std::uint64_t kFnvPrime = 1'099'511'628'211ULL;

template <typename Value>
void hashValue(std::uint64_t &hash, const Value value) noexcept {
  for (std::size_t index = 0U; index < sizeof(Value); ++index) {
    hash ^= static_cast<std::uint8_t>(
        (static_cast<std::uint64_t>(value) >> (index * 8U)) & 0xFFU);
    hash *= kFnvPrime;
  }
}

void bindCommon(
    SignalQuarantineOfflineReplayCommand &command,
    const std::uint64_t command_sequence,
    const std::uint64_t supervisor_generation,
    const SignalQuarantineReplayPolicy &policy,
    const SignalQuarantineOfflineReplaySessionConfig &session_config) noexcept {
  command.command_sequence = command_sequence;
  command.supervisor_generation = supervisor_generation;
  command.session_generation = session_config.generation;
  command.session_id = session_config.session_id;
  command.target_run_id = session_config.target_run_id;
  command.policy_generation = policy.generation;
  command.policy_id = policy.policy_id;
}

bool validCommon(const SignalQuarantineOfflineReplayCommand &command) noexcept {
  return command.version == kSignalQuarantineOfflineReplayCommandVersion &&
         command.reserved == 0U && command.command_sequence != 0U &&
         command.supervisor_generation != 0U &&
         command.session_generation != 0U && command.session_id != 0U &&
         command.target_run_id != 0U && command.policy_generation != 0U &&
         command.policy_id != 0U && command.reserved_middle == 0U &&
         command.checksum != 0U &&
         command.checksum ==
             signalQuarantineOfflineReplayCommandChecksum(command);
}

bool validActivate(
    const SignalQuarantineOfflineReplayCommand &command) noexcept {
  return command.maximum_ttl_ns != 0U && command.maximum_entries != 0U &&
         command.maximum_entries <=
             kSignalQuarantineOfflineReplayTranscriptCapacity &&
         command.scanner_generation == 0U &&
         command.audit_certificate_checksum == 0U &&
         command.record_index == 0U && command.issued_at_ns == 0U &&
         command.claim_at_ns == 0U && command.expires_at_ns == 0U;
}

bool validExecute(
    const SignalQuarantineOfflineReplayCommand &command) noexcept {
  return command.maximum_ttl_ns == 0U && command.maximum_entries == 0U &&
         command.scanner_generation != 0U &&
         command.audit_certificate_checksum != 0U &&
         command.record_index != std::numeric_limits<std::uint64_t>::max() &&
         command.issued_at_ns != 0U &&
         command.claim_at_ns >= command.issued_at_ns &&
         command.expires_at_ns > command.issued_at_ns &&
         command.claim_at_ns <= command.expires_at_ns;
}

bool validSeal(const SignalQuarantineOfflineReplayCommand &command) noexcept {
  return command.maximum_ttl_ns == 0U && command.maximum_entries == 0U &&
         command.scanner_generation == 0U &&
         command.audit_certificate_checksum == 0U &&
         command.record_index == 0U && command.issued_at_ns == 0U &&
         command.claim_at_ns == 0U && command.expires_at_ns == 0U;
}

} // namespace

SignalQuarantineOfflineReplayCommand
makeSignalQuarantineOfflineReplayActivateCommand(
    const std::uint64_t command_sequence,
    const std::uint64_t supervisor_generation,
    const SignalQuarantineReplayPolicy &policy,
    const SignalQuarantineOfflineReplaySessionConfig &session_config) noexcept {
  SignalQuarantineOfflineReplayCommand command{};
  command.operation = SignalQuarantineOfflineReplayCommandOperation::Activate;
  bindCommon(command, command_sequence, supervisor_generation, policy,
             session_config);
  command.maximum_ttl_ns = policy.maximum_ttl_ns;
  command.maximum_entries = session_config.maximum_entries;
  command.checksum = signalQuarantineOfflineReplayCommandChecksum(command);
  return command;
}

SignalQuarantineOfflineReplayCommand
makeSignalQuarantineOfflineReplayExecuteCommand(
    const std::uint64_t command_sequence,
    const std::uint64_t supervisor_generation,
    const SignalQuarantineReplayPolicy &policy,
    const SignalQuarantineOfflineReplaySessionConfig &session_config,
    const std::uint64_t scanner_generation,
    const std::uint64_t audit_certificate_checksum,
    const std::uint64_t record_index, const std::uint64_t issued_at_ns,
    const std::uint64_t claim_at_ns,
    const std::uint64_t expires_at_ns) noexcept {
  SignalQuarantineOfflineReplayCommand command{};
  command.operation =
      SignalQuarantineOfflineReplayCommandOperation::ExecuteCertifiedRecord;
  bindCommon(command, command_sequence, supervisor_generation, policy,
             session_config);
  command.scanner_generation = scanner_generation;
  command.audit_certificate_checksum = audit_certificate_checksum;
  command.record_index = record_index;
  command.issued_at_ns = issued_at_ns;
  command.claim_at_ns = claim_at_ns;
  command.expires_at_ns = expires_at_ns;
  command.checksum = signalQuarantineOfflineReplayCommandChecksum(command);
  return command;
}

SignalQuarantineOfflineReplayCommand
makeSignalQuarantineOfflineReplaySealCommand(
    const std::uint64_t command_sequence,
    const std::uint64_t supervisor_generation,
    const SignalQuarantineReplayPolicy &policy,
    const SignalQuarantineOfflineReplaySessionConfig &session_config) noexcept {
  SignalQuarantineOfflineReplayCommand command{};
  command.operation = SignalQuarantineOfflineReplayCommandOperation::Seal;
  bindCommon(command, command_sequence, supervisor_generation, policy,
             session_config);
  command.checksum = signalQuarantineOfflineReplayCommandChecksum(command);
  return command;
}

std::uint64_t signalQuarantineOfflineReplayCommandChecksum(
    const SignalQuarantineOfflineReplayCommand &command) noexcept {
  std::uint64_t hash = kFnvOffset;
  hashValue(hash, command.version);
  hashValue(hash, command.reserved);
  hashValue(hash, static_cast<std::uint32_t>(command.operation));
  hashValue(hash, command.command_sequence);
  hashValue(hash, command.supervisor_generation);
  hashValue(hash, command.session_generation);
  hashValue(hash, command.session_id);
  hashValue(hash, command.target_run_id);
  hashValue(hash, command.policy_generation);
  hashValue(hash, command.policy_id);
  hashValue(hash, command.maximum_ttl_ns);
  hashValue(hash, command.maximum_entries);
  hashValue(hash, command.reserved_middle);
  hashValue(hash, command.scanner_generation);
  hashValue(hash, command.audit_certificate_checksum);
  hashValue(hash, command.record_index);
  hashValue(hash, command.issued_at_ns);
  hashValue(hash, command.claim_at_ns);
  hashValue(hash, command.expires_at_ns);
  return hash;
}

bool validateSignalQuarantineOfflineReplayCommand(
    const SignalQuarantineOfflineReplayCommand &command) noexcept {
  if (!validCommon(command)) {
    return false;
  }
  switch (command.operation) {
  case SignalQuarantineOfflineReplayCommandOperation::Activate:
    return validActivate(command);
  case SignalQuarantineOfflineReplayCommandOperation::ExecuteCertifiedRecord:
    return validExecute(command);
  case SignalQuarantineOfflineReplayCommandOperation::Seal:
    return validSeal(command);
  }
  return false;
}

} // namespace kinetic::signal
