#include "kinetic/signal/SignalQuarantineArchiveAudit.h"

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

void hashRecord(std::uint64_t &hash,
                const SignalQuarantineArchiveRecord &record) noexcept {
  hashValue(hash, record.receipt.archive_id);
  hashValue(hash, record.record_checksum);
  hashValue(hash, record.request.checksum);
  hashValue(hash, record.request.quarantine_sequence);
  hashValue(hash, record.request.failed_session_id);
  hashValue(hash, record.request.failed_transport_generation);
  hashValue(hash, record.request.failed_output_epoch);
  hashValue(hash, record.request.recovery_output_epoch);
  hashValue(hash, record.request.frame_fingerprint);
}

} // namespace

std::uint64_t signalQuarantineArchiveAuditSummaryChecksum(
    const SignalQuarantineArchiveAuditSummary &summary) noexcept {
  std::uint64_t hash = kFnvOffset;
  hashValue(hash, summary.scanner_generation);
  hashValue(hash, summary.expected_records);
  hashValue(hash, summary.accepted_records);
  hashValue(hash, summary.first_archive_id);
  hashValue(hash, summary.last_archive_id);
  hashValue(hash, summary.first_quarantine_sequence);
  hashValue(hash, summary.last_quarantine_sequence);
  hashValue(hash, summary.first_failed_session_id);
  hashValue(hash, summary.last_failed_session_id);
  hashValue(hash, summary.rolling_checksum);
  hashValue(hash, summary.trailing_bytes);
  hash ^= summary.complete ? 1U : 0U;
  hash *= kFnvPrime;
  return hash;
}

bool validateSignalQuarantineArchiveAuditSummary(
    const SignalQuarantineArchiveAuditSummary &summary) noexcept {
  const bool empty_shape = summary.expected_records == 0U &&
                           summary.first_archive_id == 0U &&
                           summary.last_archive_id == 0U &&
                           summary.first_quarantine_sequence == 0U &&
                           summary.last_quarantine_sequence == 0U &&
                           summary.first_failed_session_id == 0U &&
                           summary.last_failed_session_id == 0U;
  const bool populated_shape =
      summary.expected_records != 0U && summary.first_archive_id == 1U &&
      summary.last_archive_id == summary.expected_records &&
      summary.first_quarantine_sequence != 0U &&
      summary.last_quarantine_sequence != 0U &&
      summary.first_failed_session_id != 0U &&
      summary.last_failed_session_id != 0U;
  return summary.complete && summary.scanner_generation != 0U &&
         summary.expected_records == summary.accepted_records &&
         summary.trailing_bytes == 0U && summary.rolling_checksum != 0U &&
         (empty_shape || populated_shape) &&
         summary.certificate_checksum != 0U &&
         summary.certificate_checksum ==
             signalQuarantineArchiveAuditSummaryChecksum(summary);
}

SignalQuarantineArchiveAuditResult
SignalQuarantineArchiveAudit::begin(const std::uint64_t scanner_generation,
                                    const std::uint64_t expected_records,
                                    const std::size_t trailing_bytes) noexcept {
  saturatingIncrement(counters_.start_attempts);
  if (active_) {
    saturatingIncrement(counters_.start_rejections);
    return result(SignalQuarantineArchiveAuditStatus::AlreadyActive);
  }
  if (scanner_generation == 0U ||
      trailing_bytes >= kSignalQuarantineArchiveRecordBytes) {
    saturatingIncrement(counters_.start_rejections);
    return result(SignalQuarantineArchiveAuditStatus::InvalidStart);
  }

  summary_ = {};
  summary_.scanner_generation = scanner_generation;
  summary_.expected_records = expected_records;
  summary_.trailing_bytes = trailing_bytes;
  summary_.rolling_checksum = kFnvOffset;
  active_ = true;
  faulted_ = false;
  saturatingIncrement(counters_.starts);
  return result(SignalQuarantineArchiveAuditStatus::Started);
}

SignalQuarantineArchiveAuditResult SignalQuarantineArchiveAudit::observe(
    const std::uint64_t scanner_generation, const std::uint64_t record_index,
    const SignalQuarantineArchiveRecord &record) noexcept {
  saturatingIncrement(counters_.observe_attempts);
  if (faulted_) {
    saturatingIncrement(counters_.faulted_rejections);
    return result(SignalQuarantineArchiveAuditStatus::Faulted, record_index,
                  record.receipt.archive_id);
  }
  if (!active_) {
    return result(SignalQuarantineArchiveAuditStatus::NotActive, record_index,
                  record.receipt.archive_id);
  }
  if (scanner_generation != summary_.scanner_generation) {
    return reject(SignalQuarantineArchiveAuditStatus::GenerationMismatch,
                  record_index, record.receipt.archive_id);
  }
  if (record_index != summary_.accepted_records) {
    return reject(SignalQuarantineArchiveAuditStatus::RecordIndexMismatch,
                  record_index, record.receipt.archive_id);
  }
  if (summary_.accepted_records >= summary_.expected_records) {
    return reject(SignalQuarantineArchiveAuditStatus::RecordCountExceeded,
                  record_index, record.receipt.archive_id);
  }
  const std::uint64_t expected_archive_id = record_index + 1U;
  if (record_index == std::numeric_limits<std::uint64_t>::max() ||
      record.receipt.archive_id != expected_archive_id) {
    return reject(SignalQuarantineArchiveAuditStatus::ArchiveIdMismatch,
                  record_index, record.receipt.archive_id);
  }
  if (!validRecord(record)) {
    return reject(SignalQuarantineArchiveAuditStatus::RecordRejected,
                  record_index, record.receipt.archive_id);
  }

  if (summary_.accepted_records == 0U) {
    summary_.first_archive_id = record.receipt.archive_id;
    summary_.first_quarantine_sequence = record.request.quarantine_sequence;
    summary_.first_failed_session_id = record.request.failed_session_id;
  }
  summary_.last_archive_id = record.receipt.archive_id;
  summary_.last_quarantine_sequence = record.request.quarantine_sequence;
  summary_.last_failed_session_id = record.request.failed_session_id;
  hashRecord(summary_.rolling_checksum, record);
  ++summary_.accepted_records;
  saturatingIncrement(counters_.records_accepted);
  return result(SignalQuarantineArchiveAuditStatus::RecordAccepted);
}

SignalQuarantineArchiveAuditResult SignalQuarantineArchiveAudit::finish(
    const std::uint64_t scanner_generation) noexcept {
  if (faulted_) {
    saturatingIncrement(counters_.faulted_rejections);
    return result(SignalQuarantineArchiveAuditStatus::Faulted,
                  summary_.accepted_records);
  }
  if (!active_) {
    return result(SignalQuarantineArchiveAuditStatus::NotActive);
  }
  if (scanner_generation != summary_.scanner_generation) {
    return reject(SignalQuarantineArchiveAuditStatus::GenerationMismatch,
                  summary_.accepted_records);
  }
  if (summary_.accepted_records != summary_.expected_records) {
    saturatingIncrement(counters_.incomplete_finishes);
    return result(SignalQuarantineArchiveAuditStatus::Incomplete,
                  summary_.accepted_records);
  }
  if (summary_.trailing_bytes != 0U) {
    return reject(SignalQuarantineArchiveAuditStatus::PartialTail,
                  summary_.accepted_records);
  }

  active_ = false;
  summary_.complete = true;
  summary_.certificate_checksum =
      signalQuarantineArchiveAuditSummaryChecksum(summary_);
  saturatingIncrement(counters_.completions);
  return result(SignalQuarantineArchiveAuditStatus::Complete);
}

void SignalQuarantineArchiveAudit::resetQuiescent() noexcept {
  summary_ = {};
  active_ = false;
  faulted_ = false;
}

SignalQuarantineArchiveAuditResult SignalQuarantineArchiveAudit::result(
    const SignalQuarantineArchiveAuditStatus status,
    const std::uint64_t rejected_record_index,
    const std::uint64_t observed_archive_id) const noexcept {
  return {status, summary_, rejected_record_index, observed_archive_id};
}

SignalQuarantineArchiveAuditResult SignalQuarantineArchiveAudit::reject(
    const SignalQuarantineArchiveAuditStatus status,
    const std::uint64_t rejected_record_index,
    const std::uint64_t observed_archive_id) noexcept {
  faulted_ = true;
  active_ = false;
  if (status == SignalQuarantineArchiveAuditStatus::GenerationMismatch) {
    saturatingIncrement(counters_.generation_mismatches);
  } else if (status ==
             SignalQuarantineArchiveAuditStatus::RecordIndexMismatch) {
    saturatingIncrement(counters_.index_mismatches);
  } else if (status ==
             SignalQuarantineArchiveAuditStatus::RecordCountExceeded) {
    saturatingIncrement(counters_.count_exceeded);
  } else if (status == SignalQuarantineArchiveAuditStatus::ArchiveIdMismatch) {
    saturatingIncrement(counters_.archive_id_mismatches);
  } else if (status == SignalQuarantineArchiveAuditStatus::RecordRejected) {
    saturatingIncrement(counters_.record_rejections);
  } else if (status == SignalQuarantineArchiveAuditStatus::PartialTail) {
    saturatingIncrement(counters_.partial_tails);
  }
  return result(status, rejected_record_index, observed_archive_id);
}

void SignalQuarantineArchiveAudit::saturatingIncrement(
    std::uint64_t &value) noexcept {
  if (value != std::numeric_limits<std::uint64_t>::max()) {
    ++value;
  }
}

} // namespace kinetic::signal
