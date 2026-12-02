#pragma once

#include "kinetic/signal/SignalQuarantineArchiveAudit.h"

#include <cstdint>

namespace kinetic::signal {

inline constexpr std::uint16_t kSignalQuarantineReplayCandidateVersion = 1U;

struct SignalQuarantineReplayCandidate final {
  std::uint16_t version{kSignalQuarantineReplayCandidateVersion};
  std::uint16_t reserved{};
  std::uint32_t frame_bytes{static_cast<std::uint32_t>(kSignalWireFrameBytes)};
  std::uint64_t candidate_sequence{};
  std::uint64_t scanner_generation{};
  std::uint64_t audit_certificate_checksum{};
  std::uint64_t record_index{};
  std::uint64_t archive_id{};
  std::uint64_t failed_session_id{};
  std::uint64_t failed_transport_generation{};
  std::uint64_t failed_output_epoch{};
  std::uint64_t recovery_output_epoch{};
  std::uint64_t record_checksum{};
  std::uint64_t frame_fingerprint{};
  std::uint32_t request_checksum{};
  std::uint32_t reserved_tail{};
  SignalWireFrame frame{};
  std::uint64_t checksum{};
};

[[nodiscard]] std::uint64_t signalQuarantineReplayCandidateChecksum(
    const SignalQuarantineReplayCandidate &candidate) noexcept;
[[nodiscard]] bool validateSignalQuarantineReplayCandidate(
    const SignalQuarantineReplayCandidate &candidate) noexcept;

enum class SignalQuarantineReplaySelectionStatus : std::uint8_t {
  Selected = 0,
  InvalidAuditSummary = 1,
  GenerationMismatch = 2,
  IndexOutOfRange = 3,
  ArchiveIdMismatch = 4,
  RecordRejected = 5,
  CandidateSequenceExhausted = 6,
};

struct SignalQuarantineReplaySelectionResult final {
  SignalQuarantineReplaySelectionStatus status{
      SignalQuarantineReplaySelectionStatus::InvalidAuditSummary};
  SignalQuarantineReplayCandidate candidate{};

  [[nodiscard]] bool selected() const noexcept {
    return status == SignalQuarantineReplaySelectionStatus::Selected;
  }
};

struct SignalQuarantineReplaySelectionCounters final {
  std::uint64_t attempts{};
  std::uint64_t selected{};
  std::uint64_t invalid_audits{};
  std::uint64_t generation_mismatches{};
  std::uint64_t index_rejections{};
  std::uint64_t archive_id_mismatches{};
  std::uint64_t record_rejections{};
  std::uint64_t sequence_exhaustions{};
};

// Allocation-free selection only. It creates an inert candidate and owns no
// publisher, transport, descriptor or replay callback.
class SignalQuarantineReplayCandidateSelector final {
public:
  [[nodiscard]] SignalQuarantineReplaySelectionResult
  select(const SignalQuarantineArchiveAuditSummary &audit,
         std::uint64_t scanner_generation, std::uint64_t record_index,
         const SignalQuarantineArchiveRecord &record) noexcept;

  [[nodiscard]] std::uint64_t nextCandidateSequence() const noexcept {
    return next_candidate_sequence_;
  }
  [[nodiscard]] const SignalQuarantineReplaySelectionCounters &
  counters() const noexcept {
    return counters_;
  }

private:
  [[nodiscard]] SignalQuarantineReplaySelectionResult
  result(SignalQuarantineReplaySelectionStatus status,
         const SignalQuarantineReplayCandidate &candidate = {}) const noexcept;
  static void saturatingIncrement(std::uint64_t &value) noexcept;

  SignalQuarantineReplaySelectionCounters counters_{};
  std::uint64_t next_candidate_sequence_{1U};
};

} // namespace kinetic::signal
