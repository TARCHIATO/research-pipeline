#include "kinetic/signal/PosixSignalQuarantineOfflineTranscriptArchive.h"

#include <cerrno>
#include <fcntl.h>
#include <limits>
#include <span>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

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

int synchronizeDescriptor(const int descriptor) noexcept {
#ifdef __APPLE__
  return ::fcntl(descriptor, F_FULLFSYNC);
#else
  return ::fdatasync(descriptor);
#endif
}

PosixSignalQuarantineOfflineTranscriptReceipt
makeReceipt(const std::uint64_t archive_generation,
            const SignalQuarantineOfflineTranscriptArtifact &artifact,
            const std::size_t committed_bytes) noexcept {
  PosixSignalQuarantineOfflineTranscriptReceipt receipt{};
  receipt.committed_bytes = static_cast<std::uint32_t>(committed_bytes);
  receipt.archive_generation = archive_generation;
  receipt.transcript_generation = artifact.summary.generation;
  receipt.session_id = artifact.summary.session_id;
  receipt.target_run_id = artifact.summary.target_run_id;
  receipt.transcript_summary_checksum = artifact.summary.checksum;
  receipt.wire_checksum = artifact.wire_checksum;
  std::uint64_t durability = kFnvOffset;
  hashValue(durability, receipt.archive_generation);
  hashValue(durability, receipt.transcript_generation);
  hashValue(durability, receipt.session_id);
  hashValue(durability, receipt.target_run_id);
  hashValue(durability, receipt.transcript_summary_checksum);
  hashValue(durability, receipt.wire_checksum);
  hashValue(durability, receipt.committed_bytes);
  receipt.durability_token = durability | 1U;
  receipt.checksum =
      posixSignalQuarantineOfflineTranscriptReceiptChecksum(receipt);
  return receipt;
}

} // namespace

std::uint64_t posixSignalQuarantineOfflineTranscriptReceiptChecksum(
    const PosixSignalQuarantineOfflineTranscriptReceipt &receipt) noexcept {
  std::uint64_t hash = kFnvOffset;
  hashValue(hash, receipt.version);
  hashValue(hash, receipt.reserved);
  hashValue(hash, receipt.committed_bytes);
  hashValue(hash, receipt.archive_generation);
  hashValue(hash, receipt.transcript_generation);
  hashValue(hash, receipt.session_id);
  hashValue(hash, receipt.target_run_id);
  hashValue(hash, receipt.transcript_summary_checksum);
  hashValue(hash, receipt.wire_checksum);
  hashValue(hash, receipt.durability_token);
  return hash;
}

bool validatePosixSignalQuarantineOfflineTranscriptReceipt(
    const PosixSignalQuarantineOfflineTranscriptReceipt &receipt) noexcept {
  return receipt.version ==
             kPosixSignalQuarantineOfflineTranscriptReceiptVersion &&
         receipt.reserved == 0U &&
         receipt.committed_bytes >=
             kSignalQuarantineOfflineTranscriptHeaderBytes +
                 kSignalQuarantineOfflineTranscriptEntryBytes &&
         receipt.committed_bytes <=
             kSignalQuarantineOfflineTranscriptMaximumBytes &&
         receipt.archive_generation != 0U &&
         receipt.transcript_generation != 0U && receipt.session_id != 0U &&
         receipt.target_run_id != 0U &&
         receipt.transcript_summary_checksum != 0U &&
         receipt.wire_checksum != 0U && receipt.durability_token != 0U &&
         receipt.checksum != 0U &&
         receipt.checksum ==
             posixSignalQuarantineOfflineTranscriptReceiptChecksum(receipt);
}

PosixSignalQuarantineOfflineTranscriptArchive::
    ~PosixSignalQuarantineOfflineTranscriptArchive() noexcept {
  if (descriptor_ >= 0) {
    (void)::close(descriptor_);
  }
}

bool PosixSignalQuarantineOfflineTranscriptArchive::replaceDescriptorQuiescent(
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
      S_ISREG(metadata.st_mode) && metadata.st_size == 0 &&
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
  if (descriptor_ >= 0) {
    (void)::close(descriptor_);
  }
  descriptor_ = duplicate;
  ++generation_;
  last_error_ = 0;
  faulted_ = false;
  persisted_ = false;
  saturatingIncrement(counters_.descriptor_replacements);
  return true;
}

bool PosixSignalQuarantineOfflineTranscriptArchive::closeQuiescent() noexcept {
  if (descriptor_ >= 0) {
    (void)::close(descriptor_);
  }
  descriptor_ = -1;
  last_error_ = 0;
  faulted_ = false;
  persisted_ = false;
  return true;
}

PosixSignalQuarantineOfflineTranscriptArchiveResult
PosixSignalQuarantineOfflineTranscriptArchive::persist(
    const SignalQuarantineOfflineTranscriptFrame &frame,
    const std::size_t bytes) noexcept {
  saturatingIncrement(counters_.persist_attempts);
  if (descriptor_ < 0) {
    return result(
        PosixSignalQuarantineOfflineTranscriptArchiveStatus::NotConfigured);
  }
  if (faulted_) {
    saturatingIncrement(counters_.faulted_rejections);
    return result(PosixSignalQuarantineOfflineTranscriptArchiveStatus::Faulted);
  }
  if (persisted_) {
    saturatingIncrement(counters_.duplicate_rejections);
    return result(
        PosixSignalQuarantineOfflineTranscriptArchiveStatus::AlreadyPersisted);
  }
  if (bytes > frame.size()) {
    saturatingIncrement(counters_.invalid_transcripts);
    return result(
        PosixSignalQuarantineOfflineTranscriptArchiveStatus::InvalidTranscript,
        {}, SignalQuarantineOfflineTranscriptCodecStatus::SizeMismatch);
  }
  SignalQuarantineOfflineTranscriptArtifact artifact{};
  const auto decoded = decodeSignalQuarantineOfflineTranscript(
      std::span<const std::byte>(frame.data(), bytes), artifact);
  if (!decoded.valid()) {
    saturatingIncrement(counters_.invalid_transcripts);
    return result(
        PosixSignalQuarantineOfflineTranscriptArchiveStatus::InvalidTranscript,
        {}, decoded.status);
  }

  ssize_t written = -1;
  do {
    written = ::write(descriptor_, frame.data(), bytes);
  } while (written < 0 && errno == EINTR);
  if (written != static_cast<ssize_t>(bytes)) {
    latchFault(
        PosixSignalQuarantineOfflineTranscriptArchiveStatus::WriteFaulted,
        written < 0 ? errno : EIO);
    return result(
        PosixSignalQuarantineOfflineTranscriptArchiveStatus::WriteFaulted, {},
        decoded.status, written > 0 ? static_cast<std::size_t>(written) : 0U);
  }
  if (synchronizeDescriptor(descriptor_) != 0) {
    latchFault(PosixSignalQuarantineOfflineTranscriptArchiveStatus::SyncFaulted,
               errno);
    return result(
        PosixSignalQuarantineOfflineTranscriptArchiveStatus::SyncFaulted, {},
        decoded.status, bytes);
  }

  const auto receipt = makeReceipt(generation_, artifact, bytes);
  persisted_ = true;
  last_error_ = 0;
  saturatingIncrement(counters_.persisted);
  return result(PosixSignalQuarantineOfflineTranscriptArchiveStatus::Persisted,
                receipt, decoded.status, bytes);
}

PosixSignalQuarantineOfflineTranscriptArchiveResult
PosixSignalQuarantineOfflineTranscriptArchive::result(
    const PosixSignalQuarantineOfflineTranscriptArchiveStatus status,
    const PosixSignalQuarantineOfflineTranscriptReceipt &receipt,
    const SignalQuarantineOfflineTranscriptCodecStatus codec_status,
    const std::size_t committed_bytes) const noexcept {
  return {status,      receipt,         codec_status,
          generation_, committed_bytes, last_error_};
}

void PosixSignalQuarantineOfflineTranscriptArchive::latchFault(
    const PosixSignalQuarantineOfflineTranscriptArchiveStatus status,
    const int system_error) noexcept {
  faulted_ = true;
  last_error_ = system_error;
  if (status ==
      PosixSignalQuarantineOfflineTranscriptArchiveStatus::WriteFaulted) {
    saturatingIncrement(counters_.write_faults);
  } else if (status ==
             PosixSignalQuarantineOfflineTranscriptArchiveStatus::SyncFaulted) {
    saturatingIncrement(counters_.sync_faults);
  }
}

void PosixSignalQuarantineOfflineTranscriptArchive::saturatingIncrement(
    std::uint64_t &value) noexcept {
  if (value != std::numeric_limits<std::uint64_t>::max()) {
    ++value;
  }
}

} // namespace kinetic::signal
