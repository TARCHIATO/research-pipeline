#include "kinetic/signal/SignalQuarantineReplayCandidate.h"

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

bool validRecord(const SignalQuarantineArchiveRecord &record) noexcept {
  PublishedSignalRecord native_record{};
  return record.record_checksum != 0U &&
         validateSignalQuarantineArchiveRequest(record.request, record.frame) &&
         validateSignalQuarantineArchiveReceipt(record.request,
                                                record.receipt) &&
         record.receipt.durability_token == (record.record_checksum | 1U) &&
         decodeSignalWireFrame(record.frame, native_record).valid();
}

} // namespace

std::uint64_t signalQuarantineReplayCandidateChecksum(
    const SignalQuarantineReplayCandidate &candidate) noexcept {
  std::uint64_t hash = kFnvOffset;
  hashValue(hash, candidate.version);
  hashValue(hash, candidate.reserved);
  hashValue(hash, candidate.frame_bytes);
  hashValue(hash, candidate.candidate_sequence);
  hashValue(hash, candidate.scanner_generation);
  hashValue(hash, candidate.audit_certificate_checksum);
  hashValue(hash, candidate.record_index);
  hashValue(hash, candidate.archive_id);
  hashValue(hash, candidate.failed_session_id);
  hashValue(hash, candidate.failed_transport_generation);
  hashValue(hash, candidate.failed_output_epoch);
  hashValue(hash, candidate.recovery_output_epoch);
  hashValue(hash, candidate.record_checksum);
  hashValue(hash, candidate.frame_fingerprint);
  hashValue(hash, candidate.request_checksum);
  hashValue(hash, candidate.reserved_tail);
  for (const std::byte byte : candidate.frame) {
    hash ^= std::to_integer<std::uint8_t>(byte);
    hash *= kFnvPrime;
  }
  return hash;
}

bool validateSignalQuarantineReplayCandidate(
    const SignalQuarantineReplayCandidate &candidate) noexcept {
  PublishedSignalRecord native_record{};
  return candidate.version == kSignalQuarantineReplayCandidateVersion &&
         candidate.reserved == 0U &&
         candidate.frame_bytes == kSignalWireFrameBytes &&
         candidate.candidate_sequence != 0U &&
         candidate.scanner_generation != 0U &&
         candidate.audit_certificate_checksum != 0U &&
         candidate.record_index != std::numeric_limits<std::uint64_t>::max() &&
         candidate.archive_id == candidate.record_index + 1U &&
         candidate.failed_session_id != 0U &&
         candidate.failed_transport_generation != 0U &&
         candidate.failed_output_epoch != 0U &&
         candidate.failed_output_epoch !=
             std::numeric_limits<std::uint64_t>::max() &&
         candidate.recovery_output_epoch ==
             candidate.failed_output_epoch + 1U &&
         candidate.record_checksum != 0U &&
         candidate.frame_fingerprint ==
             signalWireFrameFingerprint(candidate.frame) &&
         candidate.request_checksum != 0U && candidate.reserved_tail == 0U &&
         decodeSignalWireFrame(candidate.frame, native_record).valid() &&
         candidate.checksum != 0U &&
         candidate.checksum ==
             signalQuarantineReplayCandidateChecksum(candidate);
}

SignalQuarantineReplaySelectionResult
SignalQuarantineReplayCandidateSelector::select(
    const SignalQuarantineArchiveAuditSummary &audit,
    const std::uint64_t scanner_generation, const std::uint64_t record_index,
    const SignalQuarantineArchiveRecord &record) noexcept {
  saturatingIncrement(counters_.attempts);
  if (!validateSignalQuarantineArchiveAuditSummary(audit)) {
    saturatingIncrement(counters_.invalid_audits);
    return result(SignalQuarantineReplaySelectionStatus::InvalidAuditSummary);
  }
  if (scanner_generation != audit.scanner_generation) {
    saturatingIncrement(counters_.generation_mismatches);
    return result(SignalQuarantineReplaySelectionStatus::GenerationMismatch);
  }
  if (record_index >= audit.accepted_records) {
    saturatingIncrement(counters_.index_rejections);
    return result(SignalQuarantineReplaySelectionStatus::IndexOutOfRange);
  }
  if (record_index == std::numeric_limits<std::uint64_t>::max() ||
      record.receipt.archive_id != record_index + 1U) {
    saturatingIncrement(counters_.archive_id_mismatches);
    return result(SignalQuarantineReplaySelectionStatus::ArchiveIdMismatch);
  }
  if (!validRecord(record)) {
    saturatingIncrement(counters_.record_rejections);
    return result(SignalQuarantineReplaySelectionStatus::RecordRejected);
  }
  if (next_candidate_sequence_ == std::numeric_limits<std::uint64_t>::max()) {
    saturatingIncrement(counters_.sequence_exhaustions);
    return result(
        SignalQuarantineReplaySelectionStatus::CandidateSequenceExhausted);
  }

  SignalQuarantineReplayCandidate candidate{};
  candidate.candidate_sequence = next_candidate_sequence_;
  candidate.scanner_generation = scanner_generation;
  candidate.audit_certificate_checksum = audit.certificate_checksum;
  candidate.record_index = record_index;
  candidate.archive_id = record.receipt.archive_id;
  candidate.failed_session_id = record.request.failed_session_id;
  candidate.failed_transport_generation =
      record.request.failed_transport_generation;
  candidate.failed_output_epoch = record.request.failed_output_epoch;
  candidate.recovery_output_epoch = record.request.recovery_output_epoch;
  candidate.record_checksum = record.record_checksum;
  candidate.frame_fingerprint = record.request.frame_fingerprint;
  candidate.request_checksum = record.request.checksum;
  candidate.frame = record.frame;
  candidate.checksum = signalQuarantineReplayCandidateChecksum(candidate);
  if (!validateSignalQuarantineReplayCandidate(candidate)) {
    saturatingIncrement(counters_.record_rejections);
    return result(SignalQuarantineReplaySelectionStatus::RecordRejected);
  }

  ++next_candidate_sequence_;
  saturatingIncrement(counters_.selected);
  return result(SignalQuarantineReplaySelectionStatus::Selected, candidate);
}

SignalQuarantineReplaySelectionResult
SignalQuarantineReplayCandidateSelector::result(
    const SignalQuarantineReplaySelectionStatus status,
    const SignalQuarantineReplayCandidate &candidate) const noexcept {
  return {status, candidate};
}

void SignalQuarantineReplayCandidateSelector::saturatingIncrement(
    std::uint64_t &value) noexcept {
  if (value != std::numeric_limits<std::uint64_t>::max()) {
    ++value;
  }
}

} // namespace kinetic::signal
