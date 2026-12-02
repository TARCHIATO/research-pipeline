#include "kinetic/signal/SignalQuarantineOfflineReplay.h"

#include <bit>
#include <cstddef>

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

} // namespace

std::uint64_t signalQuarantineOfflineReplayOutcomeChecksum(
    const SignalQuarantineOfflineReplayOutcome &outcome) noexcept {
  std::uint64_t hash = kFnvOffset;
  hashValue(hash, outcome.version);
  hashValue(hash, outcome.reserved);
  hashValue(hash, static_cast<std::uint32_t>(outcome.purpose));
  hashValue(hash, outcome.target_run_id);
  hashValue(hash, outcome.policy_generation);
  hashValue(hash, outcome.policy_id);
  hashValue(hash, outcome.authorization_sequence);
  hashValue(hash, outcome.authorization_checksum);
  hashValue(hash, outcome.candidate_sequence);
  hashValue(hash, outcome.candidate_checksum);
  hashValue(hash, outcome.audit_certificate_checksum);
  hashValue(hash, outcome.record_index);
  hashValue(hash, outcome.archive_id);
  hashValue(hash, outcome.failed_output_epoch);
  hashValue(hash, outcome.recovery_output_epoch);
  hashValue(hash, outcome.frame_fingerprint);
  hashValue(hash, outcome.source_output_epoch);
  hashValue(hash, outcome.publication_sequence);
  hashValue(hash, outcome.kinetic_sequence);
  hashValue(hash, outcome.signal_plan_generation);
  hashValue(hash, outcome.pressure_plan_generation);
  hashValue(hash, outcome.ofi_plan_generation);
  hashValue(hash, outcome.evaluation_timestamp_ns);
  hashValue(hash, outcome.native_payload_checksum);
  hashValue(hash, outcome.flags);
  hashValue(hash, outcome.score_bits);
  hashValue(hash, outcome.confidence_bits);
  hashValue(hash, outcome.pressure_bits);
  hashValue(hash, outcome.raw_pressure_bits);
  hashValue(hash, outcome.valid);
  hashValue(hash, outcome.regime);
  hashValue(hash, outcome.reserved_tail);
  return hash;
}

bool validateSignalQuarantineOfflineReplayOutcome(
    const SignalQuarantineOfflineReplayOutcome &outcome) noexcept {
  return outcome.version == kSignalQuarantineOfflineReplayOutcomeVersion &&
         outcome.reserved == 0U &&
         outcome.purpose ==
             SignalQuarantineReplayPurpose::OfflineDeterministicValidation &&
         outcome.target_run_id != 0U && outcome.policy_generation != 0U &&
         outcome.policy_id != 0U && outcome.authorization_sequence != 0U &&
         outcome.authorization_checksum != 0U &&
         outcome.candidate_sequence != 0U && outcome.candidate_checksum != 0U &&
         outcome.audit_certificate_checksum != 0U &&
         outcome.archive_id == outcome.record_index + 1U &&
         outcome.failed_output_epoch != 0U &&
         outcome.recovery_output_epoch == outcome.failed_output_epoch + 1U &&
         outcome.frame_fingerprint != 0U && outcome.source_output_epoch != 0U &&
         outcome.publication_sequence != 0U && outcome.kinetic_sequence != 0U &&
         outcome.signal_plan_generation != 0U &&
         outcome.pressure_plan_generation != 0U &&
         outcome.ofi_plan_generation != 0U &&
         outcome.evaluation_timestamp_ns != 0U &&
         outcome.native_payload_checksum != 0U && outcome.valid == 1U &&
         outcome.regime <=
             static_cast<std::uint8_t>(PressureRegime::AskDominant) &&
         outcome.reserved_tail == 0U && outcome.checksum != 0U &&
         outcome.checksum ==
             signalQuarantineOfflineReplayOutcomeChecksum(outcome);
}

SignalQuarantineOfflineReplayResult runSignalQuarantineOfflineReplay(
    const std::uint64_t expected_target_run_id,
    const SignalQuarantineReplayPolicy &policy,
    const SignalQuarantineReplayCandidate &candidate,
    const SignalQuarantineReplayAuthorization &authorization,
    const SignalQuarantineReplayPermit &permit) noexcept {
  if (!validateSignalQuarantineReplayPolicy(policy)) {
    return {SignalQuarantineOfflineReplayStatus::InvalidPolicy,
            SignalWireCodecStatus::InvalidNativeRecord,
            {}};
  }
  if (!validateSignalQuarantineReplayCandidate(candidate)) {
    return {SignalQuarantineOfflineReplayStatus::InvalidCandidate,
            SignalWireCodecStatus::InvalidNativeRecord,
            {}};
  }
  if (!validateSignalQuarantineReplayAuthorization(policy, candidate,
                                                   authorization)) {
    return {SignalQuarantineOfflineReplayStatus::InvalidAuthorization,
            SignalWireCodecStatus::InvalidNativeRecord,
            {}};
  }
  if (!validateSignalQuarantineReplayPermit(authorization, candidate, permit)) {
    return {SignalQuarantineOfflineReplayStatus::InvalidPermit,
            SignalWireCodecStatus::InvalidNativeRecord,
            {}};
  }
  if (expected_target_run_id == 0U ||
      expected_target_run_id != authorization.target_run_id ||
      permit.target_run_id != expected_target_run_id) {
    return {SignalQuarantineOfflineReplayStatus::RunIdentityMismatch,
            SignalWireCodecStatus::InvalidNativeRecord,
            {}};
  }

  PublishedSignalRecord record{};
  const SignalWireCodecResult decoded =
      decodeSignalWireFrame(permit.frame, record);
  if (!decoded.valid()) {
    return {SignalQuarantineOfflineReplayStatus::DecodeRejected,
            decoded.status,
            {}};
  }

  SignalQuarantineOfflineReplayOutcome outcome{};
  outcome.target_run_id = expected_target_run_id;
  outcome.policy_generation = policy.generation;
  outcome.policy_id = policy.policy_id;
  outcome.authorization_sequence = authorization.authorization_sequence;
  outcome.authorization_checksum = authorization.checksum;
  outcome.candidate_sequence = candidate.candidate_sequence;
  outcome.candidate_checksum = candidate.checksum;
  outcome.audit_certificate_checksum = candidate.audit_certificate_checksum;
  outcome.record_index = candidate.record_index;
  outcome.archive_id = candidate.archive_id;
  outcome.failed_output_epoch = candidate.failed_output_epoch;
  outcome.recovery_output_epoch = candidate.recovery_output_epoch;
  outcome.frame_fingerprint = candidate.frame_fingerprint;
  outcome.source_output_epoch = record.output_epoch;
  outcome.publication_sequence = record.publication_sequence;
  outcome.kinetic_sequence = record.kinetic_sequence;
  outcome.signal_plan_generation = record.signal_plan_generation;
  outcome.pressure_plan_generation = record.pressure_plan_generation;
  outcome.ofi_plan_generation = record.ofi_plan_generation;
  outcome.evaluation_timestamp_ns = record.evaluation_timestamp_ns;
  outcome.native_payload_checksum = record.payload_checksum;
  outcome.flags = record.flags;
  outcome.score_bits = std::bit_cast<std::uint32_t>(record.score);
  outcome.confidence_bits = std::bit_cast<std::uint32_t>(record.confidence);
  outcome.pressure_bits = std::bit_cast<std::uint32_t>(record.pressure);
  outcome.raw_pressure_bits = std::bit_cast<std::uint32_t>(record.raw_pressure);
  outcome.valid = record.valid;
  outcome.regime = record.regime;
  outcome.checksum = signalQuarantineOfflineReplayOutcomeChecksum(outcome);
  if (!validateSignalQuarantineOfflineReplayOutcome(outcome)) {
    return {SignalQuarantineOfflineReplayStatus::DecodeRejected,
            SignalWireCodecStatus::DecodedRecordRejected,
            {}};
  }
  return {SignalQuarantineOfflineReplayStatus::Completed, decoded.status,
          outcome};
}

} // namespace kinetic::signal
