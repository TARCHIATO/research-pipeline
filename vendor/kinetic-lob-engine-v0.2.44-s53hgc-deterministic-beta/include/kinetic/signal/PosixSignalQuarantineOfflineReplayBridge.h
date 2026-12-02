#pragma once

#include "kinetic/signal/PosixSignalQuarantineArchiveScanner.h"
#include "kinetic/signal/SignalQuarantineOfflineReplaySupervisor.h"

#include <cstdint>

namespace kinetic::signal {

enum class PosixSignalQuarantineOfflineReplayBridgeStatus : std::uint8_t {
  Executed = 0,
  InvalidCommand = 1,
  InvalidAuditSummary = 2,
  ScannerUnavailable = 3,
  ScannerGenerationMismatch = 4,
  ArchiveShapeMismatch = 5,
  InspectionRejected = 6,
  SupervisorRejected = 7,
};

struct PosixSignalQuarantineOfflineReplayBridgeResult final {
  PosixSignalQuarantineOfflineReplayBridgeStatus status{
      PosixSignalQuarantineOfflineReplayBridgeStatus::InvalidCommand};
  PosixSignalQuarantineArchiveInspectionStatus inspection_status{
      PosixSignalQuarantineArchiveInspectionStatus::NotConfigured};
  SignalQuarantineOfflineReplaySupervisorResult supervisor{};

  [[nodiscard]] bool executed() const noexcept {
    return status == PosixSignalQuarantineOfflineReplayBridgeStatus::Executed;
  }
};

struct PosixSignalQuarantineOfflineReplayBridgeCounters final {
  std::uint64_t attempts{};
  std::uint64_t executed{};
  std::uint64_t command_rejections{};
  std::uint64_t audit_rejections{};
  std::uint64_t scanner_rejections{};
  std::uint64_t inspection_rejections{};
  std::uint64_t supervisor_rejections{};
};

// Single-supervisor bridge. One call performs at most one certified positional
// inspection and one offline supervisor execution. It owns no descriptor.
class PosixSignalQuarantineOfflineReplayBridge final {
public:
  [[nodiscard]] PosixSignalQuarantineOfflineReplayBridgeResult
  execute(PosixSignalQuarantineArchiveScanner &scanner,
          SignalQuarantineOfflineReplaySupervisor &supervisor,
          const SignalQuarantineArchiveAuditSummary &audit,
          const SignalQuarantineOfflineReplayCommand &command) noexcept;

  [[nodiscard]] const PosixSignalQuarantineOfflineReplayBridgeCounters &
  counters() const noexcept {
    return counters_;
  }

private:
  [[nodiscard]] PosixSignalQuarantineOfflineReplayBridgeResult
  result(PosixSignalQuarantineOfflineReplayBridgeStatus status,
         PosixSignalQuarantineArchiveInspectionStatus inspection_status =
             PosixSignalQuarantineArchiveInspectionStatus::NotConfigured,
         const SignalQuarantineOfflineReplaySupervisorResult &supervisor = {})
      const noexcept;
  static void saturatingIncrement(std::uint64_t &value) noexcept;

  PosixSignalQuarantineOfflineReplayBridgeCounters counters_{};
};

} // namespace kinetic::signal
