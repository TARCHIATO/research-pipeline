#pragma once

#include "kinetic/signal/SignalQuarantineOfflineReplaySession.h"

#include <cstdint>

namespace kinetic::signal {

inline constexpr std::uint16_t kSignalQuarantineOfflineReplayCommandVersion =
    1U;

enum class SignalQuarantineOfflineReplayCommandOperation : std::uint32_t {
  Activate = 1U,
  ExecuteCertifiedRecord = 2U,
  Seal = 3U,
};

// Canonical local control-plane envelope. Fields not used by an operation must
// be zero, preventing one command kind from smuggling authority for another.
struct SignalQuarantineOfflineReplayCommand final {
  std::uint16_t version{kSignalQuarantineOfflineReplayCommandVersion};
  std::uint16_t reserved{};
  SignalQuarantineOfflineReplayCommandOperation operation{
      SignalQuarantineOfflineReplayCommandOperation::Activate};
  std::uint64_t command_sequence{};
  std::uint64_t supervisor_generation{};
  std::uint64_t session_generation{};
  std::uint64_t session_id{};
  std::uint64_t target_run_id{};
  std::uint64_t policy_generation{};
  std::uint64_t policy_id{};
  std::uint64_t maximum_ttl_ns{};
  std::uint32_t maximum_entries{};
  std::uint32_t reserved_middle{};
  std::uint64_t scanner_generation{};
  std::uint64_t audit_certificate_checksum{};
  std::uint64_t record_index{};
  std::uint64_t issued_at_ns{};
  std::uint64_t claim_at_ns{};
  std::uint64_t expires_at_ns{};
  std::uint64_t checksum{};
};

[[nodiscard]] SignalQuarantineOfflineReplayCommand
makeSignalQuarantineOfflineReplayActivateCommand(
    std::uint64_t command_sequence, std::uint64_t supervisor_generation,
    const SignalQuarantineReplayPolicy &policy,
    const SignalQuarantineOfflineReplaySessionConfig &session_config) noexcept;

[[nodiscard]] SignalQuarantineOfflineReplayCommand
makeSignalQuarantineOfflineReplayExecuteCommand(
    std::uint64_t command_sequence, std::uint64_t supervisor_generation,
    const SignalQuarantineReplayPolicy &policy,
    const SignalQuarantineOfflineReplaySessionConfig &session_config,
    std::uint64_t scanner_generation, std::uint64_t audit_certificate_checksum,
    std::uint64_t record_index, std::uint64_t issued_at_ns,
    std::uint64_t claim_at_ns, std::uint64_t expires_at_ns) noexcept;

[[nodiscard]] SignalQuarantineOfflineReplayCommand
makeSignalQuarantineOfflineReplaySealCommand(
    std::uint64_t command_sequence, std::uint64_t supervisor_generation,
    const SignalQuarantineReplayPolicy &policy,
    const SignalQuarantineOfflineReplaySessionConfig &session_config) noexcept;

[[nodiscard]] std::uint64_t signalQuarantineOfflineReplayCommandChecksum(
    const SignalQuarantineOfflineReplayCommand &command) noexcept;
[[nodiscard]] bool validateSignalQuarantineOfflineReplayCommand(
    const SignalQuarantineOfflineReplayCommand &command) noexcept;

} // namespace kinetic::signal
