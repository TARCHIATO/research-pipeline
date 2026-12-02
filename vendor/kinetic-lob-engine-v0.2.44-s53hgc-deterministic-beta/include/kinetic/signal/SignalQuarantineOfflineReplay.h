#pragma once

#include "kinetic/signal/SignalQuarantineReplayAuthorization.h"

#include <cstdint>

namespace kinetic::signal {

inline constexpr std::uint16_t kSignalQuarantineOfflineReplayOutcomeVersion =
    1U;

enum class SignalQuarantineOfflineReplayStatus : std::uint8_t {
  Completed = 0,
  InvalidPolicy = 1,
  InvalidCandidate = 2,
  InvalidAuthorization = 3,
  InvalidPermit = 4,
  RunIdentityMismatch = 5,
  DecodeRejected = 6,
};

// Canonical, allocation-free evidence emitted by an offline decode only. Float
// values are represented by their IEEE-754 bits so checksum equality is exact.
struct SignalQuarantineOfflineReplayOutcome final {
  std::uint16_t version{kSignalQuarantineOfflineReplayOutcomeVersion};
  std::uint16_t reserved{};
  SignalQuarantineReplayPurpose purpose{
      SignalQuarantineReplayPurpose::OfflineDeterministicValidation};
  std::uint64_t target_run_id{};
  std::uint64_t policy_generation{};
  std::uint64_t policy_id{};
  std::uint64_t authorization_sequence{};
  std::uint64_t authorization_checksum{};
  std::uint64_t candidate_sequence{};
  std::uint64_t candidate_checksum{};
  std::uint64_t audit_certificate_checksum{};
  std::uint64_t record_index{};
  std::uint64_t archive_id{};
  std::uint64_t failed_output_epoch{};
  std::uint64_t recovery_output_epoch{};
  std::uint64_t frame_fingerprint{};
  std::uint64_t source_output_epoch{};
  std::uint64_t publication_sequence{};
  std::uint64_t kinetic_sequence{};
  std::uint64_t signal_plan_generation{};
  std::uint64_t pressure_plan_generation{};
  std::uint64_t ofi_plan_generation{};
  std::uint64_t evaluation_timestamp_ns{};
  std::uint32_t native_payload_checksum{};
  std::uint32_t flags{};
  std::uint32_t score_bits{};
  std::uint32_t confidence_bits{};
  std::uint32_t pressure_bits{};
  std::uint32_t raw_pressure_bits{};
  std::uint8_t valid{};
  std::uint8_t regime{};
  std::uint16_t reserved_tail{};
  std::uint64_t checksum{};
};

[[nodiscard]] std::uint64_t signalQuarantineOfflineReplayOutcomeChecksum(
    const SignalQuarantineOfflineReplayOutcome &outcome) noexcept;
[[nodiscard]] bool validateSignalQuarantineOfflineReplayOutcome(
    const SignalQuarantineOfflineReplayOutcome &outcome) noexcept;

struct SignalQuarantineOfflineReplayResult final {
  SignalQuarantineOfflineReplayStatus status{
      SignalQuarantineOfflineReplayStatus::InvalidPolicy};
  SignalWireCodecStatus codec_status{
      SignalWireCodecStatus::InvalidNativeRecord};
  SignalQuarantineOfflineReplayOutcome outcome{};

  [[nodiscard]] bool completed() const noexcept {
    return status == SignalQuarantineOfflineReplayStatus::Completed;
  }
};

// Pure offline operation: no descriptor, publisher, queue, endpoint, callback,
// clock or retry loop is reachable from this API.
[[nodiscard]] SignalQuarantineOfflineReplayResult
runSignalQuarantineOfflineReplay(
    std::uint64_t expected_target_run_id,
    const SignalQuarantineReplayPolicy &policy,
    const SignalQuarantineReplayCandidate &candidate,
    const SignalQuarantineReplayAuthorization &authorization,
    const SignalQuarantineReplayPermit &permit) noexcept;

} // namespace kinetic::signal
