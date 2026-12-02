#include "kinetic/signal/PosixSignalQuarantineArchiveScanner.h"

#include <cerrno>
#include <fcntl.h>
#include <limits>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace kinetic::signal {

PosixSignalQuarantineArchiveScanner::
    ~PosixSignalQuarantineArchiveScanner() noexcept {
  if (descriptor_ >= 0) {
    (void)::close(descriptor_);
  }
}

bool PosixSignalQuarantineArchiveScanner::replaceDescriptorQuiescent(
    const int source_descriptor) noexcept {
  saturatingIncrement(counters_.descriptor_replacement_attempts);
  if (source_descriptor < 0 ||
      generation_ == std::numeric_limits<std::uint64_t>::max()) {
    saturatingIncrement(counters_.descriptor_rejections);
    return false;
  }

  const int duplicate = ::dup(source_descriptor);
  struct stat metadata{};
  const int status_flags = duplicate >= 0 ? ::fcntl(duplicate, F_GETFL, 0) : -1;
  const int descriptor_flags =
      duplicate >= 0 ? ::fcntl(duplicate, F_GETFD, 0) : -1;
  const int access_mode =
      status_flags >= 0 ? status_flags & O_ACCMODE : O_WRONLY;
  const bool valid =
      duplicate >= 0 && ::fstat(duplicate, &metadata) == 0 &&
      S_ISREG(metadata.st_mode) && metadata.st_size >= 0 &&
      access_mode == O_RDONLY && descriptor_flags >= 0 &&
      ::fcntl(duplicate, F_SETFD, descriptor_flags | FD_CLOEXEC) == 0 &&
      ::flock(duplicate, LOCK_SH | LOCK_NB) == 0;
  if (!valid) {
    if (duplicate >= 0) {
      (void)::close(duplicate);
    }
    saturatingIncrement(counters_.descriptor_rejections);
    return false;
  }

  const std::uint64_t captured_bytes =
      static_cast<std::uint64_t>(metadata.st_size);
  if (descriptor_ >= 0) {
    (void)::close(descriptor_);
  }
  descriptor_ = duplicate;
  ++generation_;
  captured_bytes_ = captured_bytes;
  complete_record_count_ = captured_bytes / kSignalQuarantineArchiveRecordBytes;
  trailing_bytes_ = static_cast<std::size_t>(
      captured_bytes % kSignalQuarantineArchiveRecordBytes);
  next_record_index_ = 0U;
  last_error_ = 0;
  faulted_ = false;
  saturatingIncrement(counters_.descriptor_replacements);
  return true;
}

bool PosixSignalQuarantineArchiveScanner::closeQuiescent() noexcept {
  if (descriptor_ >= 0) {
    (void)::close(descriptor_);
  }
  descriptor_ = -1;
  captured_bytes_ = 0U;
  complete_record_count_ = 0U;
  trailing_bytes_ = 0U;
  next_record_index_ = 0U;
  last_error_ = 0;
  faulted_ = false;
  return true;
}

PosixSignalQuarantineArchiveScanResult
PosixSignalQuarantineArchiveScanner::scanNext() noexcept {
  saturatingIncrement(counters_.scan_attempts);
  if (descriptor_ < 0) {
    return result(PosixSignalQuarantineArchiveScanStatus::NotConfigured);
  }
  if (faulted_) {
    saturatingIncrement(counters_.faulted_rejections);
    return result(PosixSignalQuarantineArchiveScanStatus::Faulted, {},
                  SignalQuarantineArchiveRecordStatus::Valid, last_error_);
  }

  struct stat metadata{};
  if (::fstat(descriptor_, &metadata) != 0 || metadata.st_size < 0) {
    const int system_error = metadata.st_size < 0 ? EIO : errno;
    latchFault(PosixSignalQuarantineArchiveScanStatus::ReadFaulted,
               system_error);
    return result(PosixSignalQuarantineArchiveScanStatus::ReadFaulted, {},
                  SignalQuarantineArchiveRecordStatus::Valid, system_error);
  }
  if (static_cast<std::uint64_t>(metadata.st_size) != captured_bytes_) {
    latchFault(PosixSignalQuarantineArchiveScanStatus::ArchiveChanged);
    return result(PosixSignalQuarantineArchiveScanStatus::ArchiveChanged);
  }

  if (next_record_index_ == complete_record_count_) {
    if (trailing_bytes_ != 0U) {
      latchFault(PosixSignalQuarantineArchiveScanStatus::PartialTail);
      return result(PosixSignalQuarantineArchiveScanStatus::PartialTail);
    }
    saturatingIncrement(counters_.clean_ends);
    return result(PosixSignalQuarantineArchiveScanStatus::EndOfArchive);
  }

  SignalQuarantineArchiveRecordBuffer encoded{};
  const std::uint64_t byte_offset =
      next_record_index_ * kSignalQuarantineArchiveRecordBytes;
  ssize_t bytes_read = -1;
  do {
    bytes_read = ::pread(descriptor_, encoded.data(), encoded.size(),
                         static_cast<off_t>(byte_offset));
  } while (bytes_read < 0 && errno == EINTR);
  if (bytes_read != static_cast<ssize_t>(encoded.size())) {
    const int system_error = bytes_read < 0 ? errno : EIO;
    latchFault(PosixSignalQuarantineArchiveScanStatus::ReadFaulted,
               system_error);
    return result(PosixSignalQuarantineArchiveScanStatus::ReadFaulted, {},
                  SignalQuarantineArchiveRecordStatus::Valid, system_error);
  }

  SignalQuarantineArchiveRecord decoded{};
  const SignalQuarantineArchiveRecordResult decoded_result =
      decodeSignalQuarantineArchiveRecord(encoded, decoded);
  if (!decoded_result.valid()) {
    latchFault(PosixSignalQuarantineArchiveScanStatus::DecodeRejected);
    return result(PosixSignalQuarantineArchiveScanStatus::DecodeRejected, {},
                  decoded_result.status);
  }

  const PosixSignalQuarantineArchiveScanResult ready =
      result(PosixSignalQuarantineArchiveScanStatus::RecordReady, decoded);
  ++next_record_index_;
  saturatingIncrement(counters_.records_ready);
  return ready;
}

PosixSignalQuarantineArchiveInspectionResult
PosixSignalQuarantineArchiveScanner::inspectAt(
    const SignalQuarantineArchiveAuditSummary &audit,
    const std::uint64_t record_index) noexcept {
  saturatingIncrement(counters_.inspection_attempts);
  if (descriptor_ < 0) {
    saturatingIncrement(counters_.inspection_contract_rejections);
    return inspectionResult(
        PosixSignalQuarantineArchiveInspectionStatus::NotConfigured,
        record_index);
  }
  if (faulted_) {
    saturatingIncrement(counters_.inspection_contract_rejections);
    return inspectionResult(
        PosixSignalQuarantineArchiveInspectionStatus::ScannerFaulted,
        record_index, {}, SignalQuarantineArchiveRecordStatus::Valid,
        last_error_);
  }
  if (!validateSignalQuarantineArchiveAuditSummary(audit)) {
    saturatingIncrement(counters_.inspection_contract_rejections);
    return inspectionResult(
        PosixSignalQuarantineArchiveInspectionStatus::InvalidAuditSummary,
        record_index);
  }
  if (audit.scanner_generation != generation_) {
    saturatingIncrement(counters_.inspection_contract_rejections);
    return inspectionResult(
        PosixSignalQuarantineArchiveInspectionStatus::GenerationMismatch,
        record_index);
  }
  if (audit.expected_records != complete_record_count_ ||
      audit.accepted_records != complete_record_count_ ||
      audit.trailing_bytes != trailing_bytes_ || trailing_bytes_ != 0U) {
    saturatingIncrement(counters_.inspection_contract_rejections);
    return inspectionResult(
        PosixSignalQuarantineArchiveInspectionStatus::ArchiveShapeMismatch,
        record_index);
  }
  if (record_index >= complete_record_count_) {
    saturatingIncrement(counters_.inspection_contract_rejections);
    return inspectionResult(
        PosixSignalQuarantineArchiveInspectionStatus::IndexOutOfRange,
        record_index);
  }

  struct stat metadata{};
  if (::fstat(descriptor_, &metadata) != 0 || metadata.st_size < 0) {
    const int system_error = metadata.st_size < 0 ? EIO : errno;
    latchFault(PosixSignalQuarantineArchiveScanStatus::ReadFaulted,
               system_error);
    saturatingIncrement(counters_.inspection_io_rejections);
    return inspectionResult(
        PosixSignalQuarantineArchiveInspectionStatus::ReadFaulted, record_index,
        {}, SignalQuarantineArchiveRecordStatus::Valid, system_error);
  }
  if (static_cast<std::uint64_t>(metadata.st_size) != captured_bytes_) {
    latchFault(PosixSignalQuarantineArchiveScanStatus::ArchiveChanged);
    saturatingIncrement(counters_.inspection_io_rejections);
    return inspectionResult(
        PosixSignalQuarantineArchiveInspectionStatus::ArchiveChanged,
        record_index);
  }

  SignalQuarantineArchiveRecordBuffer encoded{};
  const std::uint64_t byte_offset =
      record_index * kSignalQuarantineArchiveRecordBytes;
  ssize_t bytes_read = -1;
  do {
    bytes_read = ::pread(descriptor_, encoded.data(), encoded.size(),
                         static_cast<off_t>(byte_offset));
  } while (bytes_read < 0 && errno == EINTR);
  if (bytes_read != static_cast<ssize_t>(encoded.size())) {
    const int system_error = bytes_read < 0 ? errno : EIO;
    latchFault(PosixSignalQuarantineArchiveScanStatus::ReadFaulted,
               system_error);
    saturatingIncrement(counters_.inspection_io_rejections);
    return inspectionResult(
        PosixSignalQuarantineArchiveInspectionStatus::ReadFaulted, record_index,
        {}, SignalQuarantineArchiveRecordStatus::Valid, system_error);
  }

  SignalQuarantineArchiveRecord decoded{};
  const SignalQuarantineArchiveRecordResult decoded_result =
      decodeSignalQuarantineArchiveRecord(encoded, decoded);
  if (!decoded_result.valid()) {
    latchFault(PosixSignalQuarantineArchiveScanStatus::DecodeRejected);
    saturatingIncrement(counters_.inspection_io_rejections);
    return inspectionResult(
        PosixSignalQuarantineArchiveInspectionStatus::DecodeRejected,
        record_index, {}, decoded_result.status);
  }
  if (record_index == std::numeric_limits<std::uint64_t>::max() ||
      decoded.receipt.archive_id != record_index + 1U) {
    latchFault(PosixSignalQuarantineArchiveScanStatus::DecodeRejected);
    saturatingIncrement(counters_.inspection_io_rejections);
    return inspectionResult(
        PosixSignalQuarantineArchiveInspectionStatus::ArchiveIdMismatch,
        record_index, decoded);
  }

  saturatingIncrement(counters_.inspections_ready);
  return inspectionResult(
      PosixSignalQuarantineArchiveInspectionStatus::RecordReady, record_index,
      decoded);
}

PosixSignalQuarantineArchiveScanResult
PosixSignalQuarantineArchiveScanner::result(
    const PosixSignalQuarantineArchiveScanStatus status,
    const SignalQuarantineArchiveRecord &record,
    const SignalQuarantineArchiveRecordStatus codec_status,
    const int system_error) const noexcept {
  return {status,
          record,
          codec_status,
          generation_,
          next_record_index_,
          next_record_index_ * kSignalQuarantineArchiveRecordBytes,
          captured_bytes_,
          trailing_bytes_,
          system_error};
}

PosixSignalQuarantineArchiveInspectionResult
PosixSignalQuarantineArchiveScanner::inspectionResult(
    const PosixSignalQuarantineArchiveInspectionStatus status,
    const std::uint64_t record_index,
    const SignalQuarantineArchiveRecord &record,
    const SignalQuarantineArchiveRecordStatus codec_status,
    const int system_error) const noexcept {
  return {status,       record,
          codec_status, generation_,
          record_index, record_index * kSignalQuarantineArchiveRecordBytes,
          system_error};
}

void PosixSignalQuarantineArchiveScanner::latchFault(
    const PosixSignalQuarantineArchiveScanStatus status,
    const int system_error) noexcept {
  faulted_ = true;
  last_error_ = system_error;
  if (status == PosixSignalQuarantineArchiveScanStatus::PartialTail) {
    saturatingIncrement(counters_.partial_tails);
  } else if (status == PosixSignalQuarantineArchiveScanStatus::ArchiveChanged) {
    saturatingIncrement(counters_.archive_changes);
  } else if (status == PosixSignalQuarantineArchiveScanStatus::ReadFaulted) {
    saturatingIncrement(counters_.read_faults);
  } else if (status == PosixSignalQuarantineArchiveScanStatus::DecodeRejected) {
    saturatingIncrement(counters_.decode_rejections);
  }
}

void PosixSignalQuarantineArchiveScanner::saturatingIncrement(
    std::uint64_t &value) noexcept {
  if (value != std::numeric_limits<std::uint64_t>::max()) {
    ++value;
  }
}

} // namespace kinetic::signal
