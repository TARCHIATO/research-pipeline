#pragma once

#include "kinetic/signal/PosixSignalQuarantineOfflineTranscriptArchive.h"

#include <cstddef>
#include <cstdint>

namespace kinetic::signal {

enum class PosixSignalQuarantineOfflineTranscriptVerifyStatus : std::uint8_t {
  Verified = 0,
  NotConfigured = 1,
  InvalidReceipt = 2,
  ReceiptMismatch = 3,
  ArchiveChanged = 4,
  ReadFaulted = 5,
  DecodeRejected = 6,
  Faulted = 7,
};

struct PosixSignalQuarantineOfflineTranscriptVerifyResult final {
  PosixSignalQuarantineOfflineTranscriptVerifyStatus status{
      PosixSignalQuarantineOfflineTranscriptVerifyStatus::NotConfigured};
  SignalQuarantineOfflineTranscriptArtifact artifact{};
  SignalQuarantineOfflineTranscriptCodecStatus codec_status{
      SignalQuarantineOfflineTranscriptCodecStatus::Valid};
  std::uint64_t generation{};
  std::size_t captured_bytes{};
  int system_error{};

  [[nodiscard]] bool verified() const noexcept {
    return status ==
           PosixSignalQuarantineOfflineTranscriptVerifyStatus::Verified;
  }
};

struct PosixSignalQuarantineOfflineTranscriptVerifierCounters final {
  std::uint64_t descriptor_replacement_attempts{};
  std::uint64_t descriptor_replacements{};
  std::uint64_t descriptor_rejections{};
  std::uint64_t verification_attempts{};
  std::uint64_t verified{};
  std::uint64_t invalid_receipts{};
  std::uint64_t receipt_mismatches{};
  std::uint64_t archive_changes{};
  std::uint64_t read_faults{};
  std::uint64_t decode_rejections{};
  std::uint64_t faulted_rejections{};
};

// Single-supervisor-thread, bounded read-only verifier. The runtime supplies
// an O_RDONLY regular file and retains all path and lifecycle policy.
class PosixSignalQuarantineOfflineTranscriptVerifier final {
public:
  PosixSignalQuarantineOfflineTranscriptVerifier() = default;
  PosixSignalQuarantineOfflineTranscriptVerifier(
      const PosixSignalQuarantineOfflineTranscriptVerifier &) = delete;
  PosixSignalQuarantineOfflineTranscriptVerifier &
  operator=(const PosixSignalQuarantineOfflineTranscriptVerifier &) = delete;
  ~PosixSignalQuarantineOfflineTranscriptVerifier() noexcept;

  [[nodiscard]] bool replaceDescriptorQuiescent(int source_descriptor) noexcept;
  [[nodiscard]] bool closeQuiescent() noexcept;
  [[nodiscard]] PosixSignalQuarantineOfflineTranscriptVerifyResult
  verify(const PosixSignalQuarantineOfflineTranscriptReceipt &receipt) noexcept;

  [[nodiscard]] bool configured() const noexcept { return descriptor_ >= 0; }
  [[nodiscard]] bool faulted() const noexcept { return faulted_; }
  [[nodiscard]] std::uint64_t generation() const noexcept {
    return generation_;
  }
  [[nodiscard]] std::size_t capturedBytes() const noexcept {
    return captured_bytes_;
  }
  [[nodiscard]] const PosixSignalQuarantineOfflineTranscriptVerifierCounters &
  counters() const noexcept {
    return counters_;
  }

private:
  [[nodiscard]] PosixSignalQuarantineOfflineTranscriptVerifyResult
  result(PosixSignalQuarantineOfflineTranscriptVerifyStatus status,
         const SignalQuarantineOfflineTranscriptArtifact &artifact = {},
         SignalQuarantineOfflineTranscriptCodecStatus codec_status =
             SignalQuarantineOfflineTranscriptCodecStatus::Valid,
         int system_error = 0) const noexcept;
  void latchFault(PosixSignalQuarantineOfflineTranscriptVerifyStatus status,
                  int system_error = 0) noexcept;
  static void saturatingIncrement(std::uint64_t &value) noexcept;

  PosixSignalQuarantineOfflineTranscriptVerifierCounters counters_{};
  std::uint64_t generation_{};
  std::size_t captured_bytes_{};
  int descriptor_{-1};
  int last_error_{};
  bool faulted_{false};
};

} // namespace kinetic::signal
