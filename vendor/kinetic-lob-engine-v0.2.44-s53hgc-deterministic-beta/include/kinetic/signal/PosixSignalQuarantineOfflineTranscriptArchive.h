#pragma once

#include "kinetic/signal/SignalQuarantineOfflineTranscriptCodec.h"

#include <cstddef>
#include <cstdint>

namespace kinetic::signal {

inline constexpr std::uint16_t
    kPosixSignalQuarantineOfflineTranscriptReceiptVersion = 1U;

struct PosixSignalQuarantineOfflineTranscriptReceipt final {
  std::uint16_t version{kPosixSignalQuarantineOfflineTranscriptReceiptVersion};
  std::uint16_t reserved{};
  std::uint32_t committed_bytes{};
  std::uint64_t archive_generation{};
  std::uint64_t transcript_generation{};
  std::uint64_t session_id{};
  std::uint64_t target_run_id{};
  std::uint64_t transcript_summary_checksum{};
  std::uint64_t wire_checksum{};
  std::uint64_t durability_token{};
  std::uint64_t checksum{};
};

[[nodiscard]] std::uint64_t
posixSignalQuarantineOfflineTranscriptReceiptChecksum(
    const PosixSignalQuarantineOfflineTranscriptReceipt &receipt) noexcept;
[[nodiscard]] bool validatePosixSignalQuarantineOfflineTranscriptReceipt(
    const PosixSignalQuarantineOfflineTranscriptReceipt &receipt) noexcept;

enum class PosixSignalQuarantineOfflineTranscriptArchiveStatus : std::uint8_t {
  Persisted = 0,
  NotConfigured = 1,
  InvalidTranscript = 2,
  AlreadyPersisted = 3,
  WriteFaulted = 4,
  SyncFaulted = 5,
  Faulted = 6,
};

struct PosixSignalQuarantineOfflineTranscriptArchiveResult final {
  PosixSignalQuarantineOfflineTranscriptArchiveStatus status{
      PosixSignalQuarantineOfflineTranscriptArchiveStatus::NotConfigured};
  PosixSignalQuarantineOfflineTranscriptReceipt receipt{};
  SignalQuarantineOfflineTranscriptCodecStatus codec_status{
      SignalQuarantineOfflineTranscriptCodecStatus::Valid};
  std::uint64_t generation{};
  std::size_t committed_bytes{};
  int system_error{};

  [[nodiscard]] bool persisted() const noexcept {
    return status ==
           PosixSignalQuarantineOfflineTranscriptArchiveStatus::Persisted;
  }
};

struct PosixSignalQuarantineOfflineTranscriptArchiveCounters final {
  std::uint64_t descriptor_replacement_attempts{};
  std::uint64_t descriptor_replacements{};
  std::uint64_t descriptor_rejections{};
  std::uint64_t persist_attempts{};
  std::uint64_t persisted{};
  std::uint64_t invalid_transcripts{};
  std::uint64_t duplicate_rejections{};
  std::uint64_t write_faults{};
  std::uint64_t sync_faults{};
  std::uint64_t faulted_rejections{};
};

// Single-supervisor-thread, one-transcript-per-file durable sink. The runtime
// owns path selection and supplies an empty O_APPEND regular file descriptor.
class PosixSignalQuarantineOfflineTranscriptArchive final {
public:
  PosixSignalQuarantineOfflineTranscriptArchive() = default;
  PosixSignalQuarantineOfflineTranscriptArchive(
      const PosixSignalQuarantineOfflineTranscriptArchive &) = delete;
  PosixSignalQuarantineOfflineTranscriptArchive &
  operator=(const PosixSignalQuarantineOfflineTranscriptArchive &) = delete;
  ~PosixSignalQuarantineOfflineTranscriptArchive() noexcept;

  [[nodiscard]] bool replaceDescriptorQuiescent(int source_descriptor) noexcept;
  [[nodiscard]] bool closeQuiescent() noexcept;
  [[nodiscard]] PosixSignalQuarantineOfflineTranscriptArchiveResult
  persist(const SignalQuarantineOfflineTranscriptFrame &frame,
          std::size_t bytes) noexcept;

  [[nodiscard]] bool configured() const noexcept { return descriptor_ >= 0; }
  [[nodiscard]] bool faulted() const noexcept { return faulted_; }
  [[nodiscard]] bool hasPersisted() const noexcept { return persisted_; }
  [[nodiscard]] std::uint64_t generation() const noexcept {
    return generation_;
  }
  [[nodiscard]] const PosixSignalQuarantineOfflineTranscriptArchiveCounters &
  counters() const noexcept {
    return counters_;
  }

private:
  [[nodiscard]] PosixSignalQuarantineOfflineTranscriptArchiveResult
  result(PosixSignalQuarantineOfflineTranscriptArchiveStatus status,
         const PosixSignalQuarantineOfflineTranscriptReceipt &receipt = {},
         SignalQuarantineOfflineTranscriptCodecStatus codec_status =
             SignalQuarantineOfflineTranscriptCodecStatus::Valid,
         std::size_t committed_bytes = 0U) const noexcept;
  void latchFault(PosixSignalQuarantineOfflineTranscriptArchiveStatus status,
                  int system_error) noexcept;
  static void saturatingIncrement(std::uint64_t &value) noexcept;

  PosixSignalQuarantineOfflineTranscriptArchiveCounters counters_{};
  std::uint64_t generation_{};
  int descriptor_{-1};
  int last_error_{};
  bool faulted_{false};
  bool persisted_{false};
};

} // namespace kinetic::signal
