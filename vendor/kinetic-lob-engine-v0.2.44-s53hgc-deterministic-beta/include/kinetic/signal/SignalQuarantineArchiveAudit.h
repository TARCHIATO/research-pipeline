#pragma once

#include "kinetic/signal/SignalQuarantineArchiveRecord.h"

#include <cstddef>
#include <cstdint>

namespace kinetic::signal {

enum class SignalQuarantineArchiveAuditStatus : std::uint8_t {
  Started = 0,
  RecordAccepted = 1,
  Complete = 2,
  NotActive = 3,
  AlreadyActive = 4,
  InvalidStart = 5,
  GenerationMismatch = 6,
  RecordIndexMismatch = 7,
  RecordCountExceeded = 8,
  ArchiveIdMismatch = 9,
  RecordRejected = 10,
  Incomplete = 11,
  PartialTail = 12,
  Faulted = 13,
};

struct SignalQuarantineArchiveAuditSummary final {
  std::uint64_t scanner_generation{};
  std::uint64_t expected_records{};
  std::uint64_t accepted_records{};
  std::uint64_t first_archive_id{};
  std::uint64_t last_archive_id{};
  std::uint64_t first_quarantine_sequence{};
  std::uint64_t last_quarantine_sequence{};
  std::uint64_t first_failed_session_id{};
  std::uint64_t last_failed_session_id{};
  std::uint64_t rolling_checksum{};
  std::uint64_t certificate_checksum{};
  std::size_t trailing_bytes{};
  bool complete{};
};

[[nodiscard]] std::uint64_t signalQuarantineArchiveAuditSummaryChecksum(
    const SignalQuarantineArchiveAuditSummary &summary) noexcept;
[[nodiscard]] bool validateSignalQuarantineArchiveAuditSummary(
    const SignalQuarantineArchiveAuditSummary &summary) noexcept;

struct SignalQuarantineArchiveAuditResult final {
  SignalQuarantineArchiveAuditStatus status{
      SignalQuarantineArchiveAuditStatus::NotActive};
  SignalQuarantineArchiveAuditSummary summary{};
  std::uint64_t rejected_record_index{};
  std::uint64_t observed_archive_id{};

  [[nodiscard]] bool accepted() const noexcept {
    return status == SignalQuarantineArchiveAuditStatus::Started ||
           status == SignalQuarantineArchiveAuditStatus::RecordAccepted ||
           status == SignalQuarantineArchiveAuditStatus::Complete;
  }
};

struct SignalQuarantineArchiveAuditCounters final {
  std::uint64_t start_attempts{};
  std::uint64_t starts{};
  std::uint64_t start_rejections{};
  std::uint64_t observe_attempts{};
  std::uint64_t records_accepted{};
  std::uint64_t generation_mismatches{};
  std::uint64_t index_mismatches{};
  std::uint64_t count_exceeded{};
  std::uint64_t archive_id_mismatches{};
  std::uint64_t record_rejections{};
  std::uint64_t incomplete_finishes{};
  std::uint64_t partial_tails{};
  std::uint64_t completions{};
  std::uint64_t faulted_rejections{};
};

// Allocation-free, syscall-free cross-record audit state. It consumes only
// records already accepted by the canonical decoder.
class SignalQuarantineArchiveAudit final {
public:
  [[nodiscard]] SignalQuarantineArchiveAuditResult
  begin(std::uint64_t scanner_generation, std::uint64_t expected_records,
        std::size_t trailing_bytes) noexcept;
  [[nodiscard]] SignalQuarantineArchiveAuditResult
  observe(std::uint64_t scanner_generation, std::uint64_t record_index,
          const SignalQuarantineArchiveRecord &record) noexcept;
  [[nodiscard]] SignalQuarantineArchiveAuditResult
  finish(std::uint64_t scanner_generation) noexcept;
  void resetQuiescent() noexcept;

  [[nodiscard]] bool active() const noexcept { return active_; }
  [[nodiscard]] bool faulted() const noexcept { return faulted_; }
  [[nodiscard]] const SignalQuarantineArchiveAuditSummary &
  summary() const noexcept {
    return summary_;
  }
  [[nodiscard]] const SignalQuarantineArchiveAuditCounters &
  counters() const noexcept {
    return counters_;
  }

private:
  [[nodiscard]] SignalQuarantineArchiveAuditResult
  result(SignalQuarantineArchiveAuditStatus status,
         std::uint64_t rejected_record_index = 0U,
         std::uint64_t observed_archive_id = 0U) const noexcept;
  [[nodiscard]] SignalQuarantineArchiveAuditResult
  reject(SignalQuarantineArchiveAuditStatus status,
         std::uint64_t rejected_record_index = 0U,
         std::uint64_t observed_archive_id = 0U) noexcept;
  static void saturatingIncrement(std::uint64_t &value) noexcept;

  SignalQuarantineArchiveAuditSummary summary_{};
  SignalQuarantineArchiveAuditCounters counters_{};
  bool active_{};
  bool faulted_{};
};

} // namespace kinetic::signal
