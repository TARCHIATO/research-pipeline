#include "kinetic/signal/PosixSignalQuarantineArchive.h"

#include <cerrno>
#include <fcntl.h>
#include <limits>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace kinetic::signal {
namespace {

int synchronizeDescriptor(const int descriptor) noexcept {
#ifdef __APPLE__
  return ::fcntl(descriptor, F_FULLFSYNC);
#else
  return ::fdatasync(descriptor);
#endif
}

} // namespace

PosixSignalQuarantineArchive::~PosixSignalQuarantineArchive() noexcept {
  if (descriptor_ >= 0) {
    (void)::close(descriptor_);
  }
}

bool PosixSignalQuarantineArchive::replaceDescriptorQuiescent(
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
      status_flags >= 0 ? status_flags & O_ACCMODE : O_RDONLY;
  const bool valid =
      duplicate >= 0 && ::fstat(duplicate, &metadata) == 0 &&
      S_ISREG(metadata.st_mode) && metadata.st_size >= 0 &&
      static_cast<std::uint64_t>(metadata.st_size) %
              kSignalQuarantineArchiveRecordBytes ==
          0U &&
      (access_mode == O_WRONLY || access_mode == O_RDWR) &&
      (status_flags & O_APPEND) != 0 && descriptor_flags >= 0 &&
      ::fcntl(duplicate, F_SETFD, descriptor_flags | FD_CLOEXEC) == 0 &&
      ::flock(duplicate, LOCK_EX | LOCK_NB) == 0;
  if (!valid) {
    if (duplicate >= 0) {
      (void)::close(duplicate);
    }
    saturatingIncrement(counters_.descriptor_rejections);
    return false;
  }
  const std::uint64_t existing_records =
      static_cast<std::uint64_t>(metadata.st_size) /
      kSignalQuarantineArchiveRecordBytes;
  if (existing_records == std::numeric_limits<std::uint64_t>::max()) {
    (void)::close(duplicate);
    saturatingIncrement(counters_.descriptor_rejections);
    return false;
  }
  if (descriptor_ >= 0) {
    (void)::close(descriptor_);
  }
  descriptor_ = duplicate;
  ++generation_;
  next_archive_id_ = existing_records + 1U;
  last_error_ = 0;
  faulted_ = false;
  saturatingIncrement(counters_.descriptor_replacements);
  return true;
}

bool PosixSignalQuarantineArchive::closeQuiescent() noexcept {
  if (descriptor_ >= 0) {
    (void)::close(descriptor_);
  }
  descriptor_ = -1;
  last_error_ = 0;
  faulted_ = false;
  return true;
}

PosixSignalQuarantineArchiveResult PosixSignalQuarantineArchive::persist(
    const SignalQuarantineArchiveRequest &request,
    const SignalWireFrame &frame) noexcept {
  saturatingIncrement(counters_.persist_attempts);
  if (descriptor_ < 0) {
    return result(PosixSignalQuarantineArchiveStatus::NotConfigured);
  }
  if (faulted_) {
    saturatingIncrement(counters_.faulted_rejections);
    return result(PosixSignalQuarantineArchiveStatus::Faulted);
  }
  if (!validateSignalQuarantineArchiveRequest(request, frame)) {
    saturatingIncrement(counters_.invalid_requests);
    return result(PosixSignalQuarantineArchiveStatus::InvalidRequest);
  }
  if (next_archive_id_ == std::numeric_limits<std::uint64_t>::max()) {
    return result(PosixSignalQuarantineArchiveStatus::ArchiveIdExhausted);
  }

  SignalQuarantineArchiveRecordBuffer record{};
  const SignalQuarantineArchiveRecordResult encoded =
      encodeSignalQuarantineArchiveRecord(request, frame, next_archive_id_,
                                          record);
  if (!encoded.valid()) {
    saturatingIncrement(counters_.invalid_requests);
    return result(PosixSignalQuarantineArchiveStatus::InvalidRequest);
  }
  ssize_t written = -1;
  do {
    written = ::write(descriptor_, record.data(), record.size());
  } while (written < 0 && errno == EINTR);
  if (written != static_cast<ssize_t>(record.size())) {
    latchFault(PosixSignalQuarantineArchiveStatus::WriteFaulted,
               written < 0 ? errno : EIO);
    return result(PosixSignalQuarantineArchiveStatus::WriteFaulted, {},
                  written > 0 ? static_cast<std::size_t>(written) : 0U);
  }
  if (synchronizeDescriptor(descriptor_) != 0) {
    latchFault(PosixSignalQuarantineArchiveStatus::SyncFaulted, errno);
    return result(PosixSignalQuarantineArchiveStatus::SyncFaulted, {},
                  record.size());
  }

  const SignalQuarantineArchiveReceipt receipt =
      makeSignalQuarantineArchiveReceipt(request, next_archive_id_,
                                         encoded.record_checksum | 1U);
  ++next_archive_id_;
  last_error_ = 0;
  saturatingIncrement(counters_.persisted);
  return result(PosixSignalQuarantineArchiveStatus::Persisted, receipt,
                record.size());
}

PosixSignalQuarantineArchiveResult PosixSignalQuarantineArchive::result(
    const PosixSignalQuarantineArchiveStatus status,
    const SignalQuarantineArchiveReceipt &receipt,
    const std::size_t record_bytes) const noexcept {
  return {status, receipt, generation_, record_bytes, last_error_};
}

void PosixSignalQuarantineArchive::latchFault(
    const PosixSignalQuarantineArchiveStatus status,
    const int system_error) noexcept {
  faulted_ = true;
  last_error_ = system_error;
  if (status == PosixSignalQuarantineArchiveStatus::WriteFaulted) {
    saturatingIncrement(counters_.write_faults);
  } else if (status == PosixSignalQuarantineArchiveStatus::SyncFaulted) {
    saturatingIncrement(counters_.sync_faults);
  }
}

void PosixSignalQuarantineArchive::saturatingIncrement(
    std::uint64_t &value) noexcept {
  if (value != std::numeric_limits<std::uint64_t>::max()) {
    ++value;
  }
}

} // namespace kinetic::signal
