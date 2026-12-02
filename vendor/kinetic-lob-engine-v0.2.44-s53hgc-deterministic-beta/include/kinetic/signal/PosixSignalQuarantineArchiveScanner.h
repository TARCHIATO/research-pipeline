#pragma once

#include "kinetic/signal/SignalQuarantineArchiveAudit.h"

#include <cstddef>
#include <cstdint>

namespace kinetic::signal {

enum class PosixSignalQuarantineArchiveScanStatus : std::uint8_t {
  RecordReady = 0,
  EndOfArchive = 1,
  PartialTail = 2,
  NotConfigured = 3,
  Faulted = 4,
  ArchiveChanged = 5,
  ReadFaulted = 6,
  DecodeRejected = 7,
};

struct PosixSignalQuarantineArchiveScanResult final {
  PosixSignalQuarantineArchiveScanStatus status{
      PosixSignalQuarantineArchiveScanStatus::NotConfigured};
  SignalQuarantineArchiveRecord record{};
  SignalQuarantineArchiveRecordStatus codec_status{
      SignalQuarantineArchiveRecordStatus::Valid};
  std::uint64_t generation{};
  std::uint64_t record_index{};
  std::uint64_t byte_offset{};
  std::uint64_t captured_bytes{};
  std::size_t trailing_bytes{};
  int system_error{};

  [[nodiscard]] bool ready() const noexcept {
    return status == PosixSignalQuarantineArchiveScanStatus::RecordReady;
  }
};

enum class PosixSignalQuarantineArchiveInspectionStatus : std::uint8_t {
  RecordReady = 0,
  NotConfigured = 1,
  ScannerFaulted = 2,
  InvalidAuditSummary = 3,
  GenerationMismatch = 4,
  ArchiveShapeMismatch = 5,
  IndexOutOfRange = 6,
  ArchiveChanged = 7,
  ReadFaulted = 8,
  DecodeRejected = 9,
  ArchiveIdMismatch = 10,
};

struct PosixSignalQuarantineArchiveInspectionResult final {
  PosixSignalQuarantineArchiveInspectionStatus status{
      PosixSignalQuarantineArchiveInspectionStatus::NotConfigured};
  SignalQuarantineArchiveRecord record{};
  SignalQuarantineArchiveRecordStatus codec_status{
      SignalQuarantineArchiveRecordStatus::Valid};
  std::uint64_t generation{};
  std::uint64_t record_index{};
  std::uint64_t byte_offset{};
  int system_error{};

  [[nodiscard]] bool ready() const noexcept {
    return status == PosixSignalQuarantineArchiveInspectionStatus::RecordReady;
  }
};

struct PosixSignalQuarantineArchiveScannerCounters final {
  std::uint64_t descriptor_replacement_attempts{};
  std::uint64_t descriptor_replacements{};
  std::uint64_t descriptor_rejections{};
  std::uint64_t scan_attempts{};
  std::uint64_t records_ready{};
  std::uint64_t clean_ends{};
  std::uint64_t partial_tails{};
  std::uint64_t archive_changes{};
  std::uint64_t read_faults{};
  std::uint64_t decode_rejections{};
  std::uint64_t faulted_rejections{};
  std::uint64_t inspection_attempts{};
  std::uint64_t inspections_ready{};
  std::uint64_t inspection_contract_rejections{};
  std::uint64_t inspection_io_rejections{};
};

// Single-supervisor-thread, bounded read-only control-plane scanner. The
// runtime owns path selection and supplies an O_RDONLY regular file.
class PosixSignalQuarantineArchiveScanner final {
public:
  PosixSignalQuarantineArchiveScanner() = default;
  PosixSignalQuarantineArchiveScanner(
      const PosixSignalQuarantineArchiveScanner &) = delete;
  PosixSignalQuarantineArchiveScanner &
  operator=(const PosixSignalQuarantineArchiveScanner &) = delete;
  ~PosixSignalQuarantineArchiveScanner() noexcept;

  [[nodiscard]] bool replaceDescriptorQuiescent(int source_descriptor) noexcept;
  [[nodiscard]] bool closeQuiescent() noexcept;
  [[nodiscard]] PosixSignalQuarantineArchiveScanResult scanNext() noexcept;
  [[nodiscard]] PosixSignalQuarantineArchiveInspectionResult
  inspectAt(const SignalQuarantineArchiveAuditSummary &audit,
            std::uint64_t record_index) noexcept;

  [[nodiscard]] bool configured() const noexcept { return descriptor_ >= 0; }
  [[nodiscard]] bool faulted() const noexcept { return faulted_; }
  [[nodiscard]] std::uint64_t generation() const noexcept {
    return generation_;
  }
  [[nodiscard]] std::uint64_t capturedBytes() const noexcept {
    return captured_bytes_;
  }
  [[nodiscard]] std::uint64_t completeRecordCount() const noexcept {
    return complete_record_count_;
  }
  [[nodiscard]] std::size_t trailingBytes() const noexcept {
    return trailing_bytes_;
  }
  [[nodiscard]] std::uint64_t nextRecordIndex() const noexcept {
    return next_record_index_;
  }
  [[nodiscard]] const PosixSignalQuarantineArchiveScannerCounters &
  counters() const noexcept {
    return counters_;
  }

private:
  [[nodiscard]] PosixSignalQuarantineArchiveScanResult
  result(PosixSignalQuarantineArchiveScanStatus status,
         const SignalQuarantineArchiveRecord &record = {},
         SignalQuarantineArchiveRecordStatus codec_status =
             SignalQuarantineArchiveRecordStatus::Valid,
         int system_error = 0) const noexcept;
  [[nodiscard]] PosixSignalQuarantineArchiveInspectionResult
  inspectionResult(PosixSignalQuarantineArchiveInspectionStatus status,
                   std::uint64_t record_index,
                   const SignalQuarantineArchiveRecord &record = {},
                   SignalQuarantineArchiveRecordStatus codec_status =
                       SignalQuarantineArchiveRecordStatus::Valid,
                   int system_error = 0) const noexcept;
  void latchFault(PosixSignalQuarantineArchiveScanStatus status,
                  int system_error = 0) noexcept;
  static void saturatingIncrement(std::uint64_t &value) noexcept;

  PosixSignalQuarantineArchiveScannerCounters counters_{};
  std::uint64_t generation_{};
  std::uint64_t captured_bytes_{};
  std::uint64_t complete_record_count_{};
  std::uint64_t next_record_index_{};
  std::size_t trailing_bytes_{};
  int descriptor_{-1};
  int last_error_{};
  bool faulted_{false};
};

} // namespace kinetic::signal
