#include "kinetic/signal/PosixSignalQuarantineOfflineTranscriptVerifier.h"

#include <cerrno>
#include <fcntl.h>
#include <limits>
#include <span>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace kinetic::signal {

PosixSignalQuarantineOfflineTranscriptVerifier::
    ~PosixSignalQuarantineOfflineTranscriptVerifier() noexcept {
  if (descriptor_ >= 0) {
    (void)::close(descriptor_);
  }
}

bool PosixSignalQuarantineOfflineTranscriptVerifier::replaceDescriptorQuiescent(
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
      static_cast<std::uint64_t>(metadata.st_size) >=
          kSignalQuarantineOfflineTranscriptHeaderBytes +
              kSignalQuarantineOfflineTranscriptEntryBytes &&
      static_cast<std::uint64_t>(metadata.st_size) <=
          kSignalQuarantineOfflineTranscriptMaximumBytes &&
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
  if (descriptor_ >= 0) {
    (void)::close(descriptor_);
  }
  descriptor_ = duplicate;
  ++generation_;
  captured_bytes_ = static_cast<std::size_t>(metadata.st_size);
  last_error_ = 0;
  faulted_ = false;
  saturatingIncrement(counters_.descriptor_replacements);
  return true;
}

bool PosixSignalQuarantineOfflineTranscriptVerifier::closeQuiescent() noexcept {
  if (descriptor_ >= 0) {
    (void)::close(descriptor_);
  }
  descriptor_ = -1;
  captured_bytes_ = 0U;
  last_error_ = 0;
  faulted_ = false;
  return true;
}

PosixSignalQuarantineOfflineTranscriptVerifyResult
PosixSignalQuarantineOfflineTranscriptVerifier::verify(
    const PosixSignalQuarantineOfflineTranscriptReceipt &receipt) noexcept {
  saturatingIncrement(counters_.verification_attempts);
  if (descriptor_ < 0) {
    return result(
        PosixSignalQuarantineOfflineTranscriptVerifyStatus::NotConfigured);
  }
  if (faulted_) {
    saturatingIncrement(counters_.faulted_rejections);
    return result(PosixSignalQuarantineOfflineTranscriptVerifyStatus::Faulted,
                  {}, SignalQuarantineOfflineTranscriptCodecStatus::Valid,
                  last_error_);
  }
  if (!validatePosixSignalQuarantineOfflineTranscriptReceipt(receipt)) {
    saturatingIncrement(counters_.invalid_receipts);
    return result(
        PosixSignalQuarantineOfflineTranscriptVerifyStatus::InvalidReceipt);
  }
  if (receipt.committed_bytes != captured_bytes_) {
    saturatingIncrement(counters_.receipt_mismatches);
    return result(
        PosixSignalQuarantineOfflineTranscriptVerifyStatus::ReceiptMismatch);
  }

  struct stat metadata{};
  if (::fstat(descriptor_, &metadata) != 0 || metadata.st_size < 0) {
    const int system_error = metadata.st_size < 0 ? EIO : errno;
    latchFault(PosixSignalQuarantineOfflineTranscriptVerifyStatus::ReadFaulted,
               system_error);
    return result(
        PosixSignalQuarantineOfflineTranscriptVerifyStatus::ReadFaulted, {},
        SignalQuarantineOfflineTranscriptCodecStatus::Valid, system_error);
  }
  if (static_cast<std::size_t>(metadata.st_size) != captured_bytes_) {
    latchFault(
        PosixSignalQuarantineOfflineTranscriptVerifyStatus::ArchiveChanged);
    return result(
        PosixSignalQuarantineOfflineTranscriptVerifyStatus::ArchiveChanged);
  }

  SignalQuarantineOfflineTranscriptFrame frame{};
  ssize_t bytes_read = -1;
  do {
    bytes_read = ::pread(descriptor_, frame.data(), captured_bytes_, 0);
  } while (bytes_read < 0 && errno == EINTR);
  if (bytes_read != static_cast<ssize_t>(captured_bytes_)) {
    const int system_error = bytes_read < 0 ? errno : EIO;
    latchFault(PosixSignalQuarantineOfflineTranscriptVerifyStatus::ReadFaulted,
               system_error);
    return result(
        PosixSignalQuarantineOfflineTranscriptVerifyStatus::ReadFaulted, {},
        SignalQuarantineOfflineTranscriptCodecStatus::Valid, system_error);
  }

  SignalQuarantineOfflineTranscriptArtifact artifact{};
  const auto decoded = decodeSignalQuarantineOfflineTranscript(
      std::span<const std::byte>(frame.data(), captured_bytes_), artifact);
  if (!decoded.valid()) {
    latchFault(
        PosixSignalQuarantineOfflineTranscriptVerifyStatus::DecodeRejected);
    return result(
        PosixSignalQuarantineOfflineTranscriptVerifyStatus::DecodeRejected, {},
        decoded.status);
  }
  if (receipt.transcript_generation != artifact.summary.generation ||
      receipt.session_id != artifact.summary.session_id ||
      receipt.target_run_id != artifact.summary.target_run_id ||
      receipt.transcript_summary_checksum != artifact.summary.checksum ||
      receipt.wire_checksum != artifact.wire_checksum) {
    saturatingIncrement(counters_.receipt_mismatches);
    return result(
        PosixSignalQuarantineOfflineTranscriptVerifyStatus::ReceiptMismatch,
        artifact);
  }
  saturatingIncrement(counters_.verified);
  return result(PosixSignalQuarantineOfflineTranscriptVerifyStatus::Verified,
                artifact);
}

PosixSignalQuarantineOfflineTranscriptVerifyResult
PosixSignalQuarantineOfflineTranscriptVerifier::result(
    const PosixSignalQuarantineOfflineTranscriptVerifyStatus status,
    const SignalQuarantineOfflineTranscriptArtifact &artifact,
    const SignalQuarantineOfflineTranscriptCodecStatus codec_status,
    const int system_error) const noexcept {
  return {status,      artifact,        codec_status,
          generation_, captured_bytes_, system_error};
}

void PosixSignalQuarantineOfflineTranscriptVerifier::latchFault(
    const PosixSignalQuarantineOfflineTranscriptVerifyStatus status,
    const int system_error) noexcept {
  faulted_ = true;
  last_error_ = system_error;
  if (status ==
      PosixSignalQuarantineOfflineTranscriptVerifyStatus::ArchiveChanged) {
    saturatingIncrement(counters_.archive_changes);
  } else if (status ==
             PosixSignalQuarantineOfflineTranscriptVerifyStatus::ReadFaulted) {
    saturatingIncrement(counters_.read_faults);
  } else if (status == PosixSignalQuarantineOfflineTranscriptVerifyStatus::
                           DecodeRejected) {
    saturatingIncrement(counters_.decode_rejections);
  }
}

void PosixSignalQuarantineOfflineTranscriptVerifier::saturatingIncrement(
    std::uint64_t &value) noexcept {
  if (value != std::numeric_limits<std::uint64_t>::max()) {
    ++value;
  }
}

} // namespace kinetic::signal
