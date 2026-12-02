#pragma once

#include "kinetic/signal/SignalQuarantineOfflineReplay.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace kinetic::signal {

inline constexpr std::size_t kSignalQuarantineOfflineReplayTranscriptCapacity =
    64U;
inline constexpr std::uint16_t kSignalQuarantineOfflineReplaySessionVersion =
    1U;

struct SignalQuarantineOfflineReplaySessionConfig final {
  std::uint64_t generation{};
  std::uint64_t session_id{};
  std::uint64_t target_run_id{};
  std::uint32_t maximum_entries{};
  std::uint32_t reserved{};
  std::uint64_t checksum{};
};

[[nodiscard]] SignalQuarantineOfflineReplaySessionConfig
makeSignalQuarantineOfflineReplaySessionConfig(
    std::uint64_t generation, std::uint64_t session_id,
    std::uint64_t target_run_id, std::uint32_t maximum_entries) noexcept;
[[nodiscard]] std::uint64_t signalQuarantineOfflineReplaySessionConfigChecksum(
    const SignalQuarantineOfflineReplaySessionConfig &config) noexcept;
[[nodiscard]] bool validateSignalQuarantineOfflineReplaySessionConfig(
    const SignalQuarantineOfflineReplaySessionConfig &config) noexcept;

struct SignalQuarantineOfflineReplayTranscriptEntry final {
  std::uint64_t execution_sequence{};
  std::uint64_t authorization_sequence{};
  std::uint64_t authorization_checksum{};
  std::uint64_t command_id{};
  std::uint64_t candidate_sequence{};
  std::uint64_t candidate_checksum{};
  std::uint64_t outcome_checksum{};
  std::uint64_t prior_chain_checksum{};
  std::uint64_t chain_checksum{};
};

[[nodiscard]] std::uint64_t
signalQuarantineOfflineReplayTranscriptEntryChecksum(
    const SignalQuarantineOfflineReplayTranscriptEntry &entry) noexcept;
[[nodiscard]] bool validateSignalQuarantineOfflineReplayTranscriptEntry(
    const SignalQuarantineOfflineReplayTranscriptEntry &entry) noexcept;

struct SignalQuarantineOfflineReplayTranscriptSummary final {
  std::uint16_t version{kSignalQuarantineOfflineReplaySessionVersion};
  std::uint16_t reserved{};
  std::uint32_t accepted_entries{};
  std::uint64_t generation{};
  std::uint64_t session_id{};
  std::uint64_t target_run_id{};
  std::uint64_t first_authorization_sequence{};
  std::uint64_t last_authorization_sequence{};
  std::uint64_t first_candidate_sequence{};
  std::uint64_t last_candidate_sequence{};
  std::uint64_t rolling_checksum{};
  std::uint64_t checksum{};
};

[[nodiscard]] std::uint64_t
signalQuarantineOfflineReplayTranscriptSummaryChecksum(
    const SignalQuarantineOfflineReplayTranscriptSummary &summary) noexcept;
[[nodiscard]] bool validateSignalQuarantineOfflineReplayTranscriptSummary(
    const SignalQuarantineOfflineReplayTranscriptSummary &summary) noexcept;

enum class SignalQuarantineOfflineReplaySessionState : std::uint8_t {
  Unconfigured = 0,
  Active = 1,
  Sealed = 2,
};

enum class SignalQuarantineOfflineReplaySessionStatus : std::uint8_t {
  Activated = 0,
  Executed = 1,
  Sealed = 2,
  InvalidConfig = 3,
  GenerationRejected = 4,
  SessionIdRejected = 5,
  SessionActive = 6,
  NotActive = 7,
  RunIdentityMismatch = 8,
  AuthorizationRegression = 9,
  CommandRegression = 10,
  CandidateRegression = 11,
  TranscriptFull = 12,
  ReplayRejected = 13,
  EmptyTranscript = 14,
};

struct SignalQuarantineOfflineReplaySessionResult final {
  SignalQuarantineOfflineReplaySessionStatus status{
      SignalQuarantineOfflineReplaySessionStatus::NotActive};
  SignalQuarantineOfflineReplayStatus replay_status{
      SignalQuarantineOfflineReplayStatus::InvalidPolicy};
  SignalQuarantineOfflineReplayOutcome outcome{};
  SignalQuarantineOfflineReplayTranscriptEntry entry{};
  SignalQuarantineOfflineReplayTranscriptSummary summary{};

  [[nodiscard]] bool accepted() const noexcept {
    return status == SignalQuarantineOfflineReplaySessionStatus::Activated ||
           status == SignalQuarantineOfflineReplaySessionStatus::Executed ||
           status == SignalQuarantineOfflineReplaySessionStatus::Sealed;
  }
};

struct SignalQuarantineOfflineReplaySessionCounters final {
  std::uint64_t activation_attempts{};
  std::uint64_t activations{};
  std::uint64_t execution_attempts{};
  std::uint64_t executions{};
  std::uint64_t execution_rejections{};
  std::uint64_t duplicate_or_regression_rejections{};
  std::uint64_t full_rejections{};
  std::uint64_t seal_attempts{};
  std::uint64_t seals{};
};

// Single-supervisor, fixed-capacity offline session. It records checksummed
// evidence only and cannot reach any live signal delivery component.
class SignalQuarantineOfflineReplaySession final {
public:
  [[nodiscard]] SignalQuarantineOfflineReplaySessionResult activateQuiescent(
      const SignalQuarantineOfflineReplaySessionConfig &config) noexcept;
  [[nodiscard]] SignalQuarantineOfflineReplaySessionResult
  execute(const SignalQuarantineReplayPolicy &policy,
          const SignalQuarantineReplayCandidate &candidate,
          const SignalQuarantineReplayAuthorization &authorization,
          const SignalQuarantineReplayPermit &permit) noexcept;
  [[nodiscard]] SignalQuarantineOfflineReplaySessionResult seal() noexcept;

  [[nodiscard]] SignalQuarantineOfflineReplaySessionState
  state() const noexcept {
    return state_;
  }
  [[nodiscard]] const SignalQuarantineOfflineReplaySessionConfig &
  config() const noexcept {
    return config_;
  }
  [[nodiscard]] std::size_t size() const noexcept { return size_; }
  [[nodiscard]] const SignalQuarantineOfflineReplayTranscriptEntry *
  entry(std::size_t index) const noexcept;
  [[nodiscard]] const SignalQuarantineOfflineReplayTranscriptSummary &
  summary() const noexcept {
    return summary_;
  }
  [[nodiscard]] const SignalQuarantineOfflineReplaySessionCounters &
  counters() const noexcept {
    return counters_;
  }

private:
  [[nodiscard]] SignalQuarantineOfflineReplaySessionResult
  result(SignalQuarantineOfflineReplaySessionStatus status,
         SignalQuarantineOfflineReplayStatus replay_status =
             SignalQuarantineOfflineReplayStatus::InvalidPolicy,
         const SignalQuarantineOfflineReplayOutcome &outcome = {},
         const SignalQuarantineOfflineReplayTranscriptEntry &entry = {},
         const SignalQuarantineOfflineReplayTranscriptSummary &summary = {})
      const noexcept;
  static void saturatingIncrement(std::uint64_t &value) noexcept;

  SignalQuarantineOfflineReplaySessionConfig config_{};
  std::array<SignalQuarantineOfflineReplayTranscriptEntry,
             kSignalQuarantineOfflineReplayTranscriptCapacity>
      entries_{};
  SignalQuarantineOfflineReplayTranscriptSummary summary_{};
  SignalQuarantineOfflineReplaySessionCounters counters_{};
  std::size_t size_{};
  std::uint64_t last_authorization_sequence_{};
  std::uint64_t last_command_id_{};
  std::uint64_t last_candidate_sequence_{};
  SignalQuarantineOfflineReplaySessionState state_{
      SignalQuarantineOfflineReplaySessionState::Unconfigured};
};

} // namespace kinetic::signal
