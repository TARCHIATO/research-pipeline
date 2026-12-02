#include "kinetic/signal/PosixSignalQuarantineOfflineReplayBridge.h"

#include <limits>

namespace kinetic::signal {

PosixSignalQuarantineOfflineReplayBridgeResult
PosixSignalQuarantineOfflineReplayBridge::execute(
    PosixSignalQuarantineArchiveScanner &scanner,
    SignalQuarantineOfflineReplaySupervisor &supervisor,
    const SignalQuarantineArchiveAuditSummary &audit,
    const SignalQuarantineOfflineReplayCommand &command) noexcept {
  saturatingIncrement(counters_.attempts);
  if (!validateSignalQuarantineOfflineReplayCommand(command) ||
      command.operation != SignalQuarantineOfflineReplayCommandOperation::
                               ExecuteCertifiedRecord) {
    saturatingIncrement(counters_.command_rejections);
    return result(
        PosixSignalQuarantineOfflineReplayBridgeStatus::InvalidCommand);
  }
  if (!validateSignalQuarantineArchiveAuditSummary(audit)) {
    saturatingIncrement(counters_.audit_rejections);
    return result(
        PosixSignalQuarantineOfflineReplayBridgeStatus::InvalidAuditSummary);
  }
  if (!scanner.configured() || scanner.faulted()) {
    saturatingIncrement(counters_.scanner_rejections);
    return result(
        PosixSignalQuarantineOfflineReplayBridgeStatus::ScannerUnavailable);
  }
  if (command.scanner_generation != scanner.generation() ||
      audit.scanner_generation != scanner.generation()) {
    saturatingIncrement(counters_.scanner_rejections);
    return result(PosixSignalQuarantineOfflineReplayBridgeStatus::
                      ScannerGenerationMismatch);
  }
  if (command.audit_certificate_checksum != audit.certificate_checksum ||
      audit.expected_records != scanner.completeRecordCount() ||
      audit.accepted_records != scanner.completeRecordCount() ||
      audit.trailing_bytes != scanner.trailingBytes()) {
    saturatingIncrement(counters_.audit_rejections);
    return result(
        PosixSignalQuarantineOfflineReplayBridgeStatus::ArchiveShapeMismatch);
  }

  const PosixSignalQuarantineArchiveInspectionResult inspected =
      scanner.inspectAt(audit, command.record_index);
  if (!inspected.ready()) {
    saturatingIncrement(counters_.inspection_rejections);
    return result(
        PosixSignalQuarantineOfflineReplayBridgeStatus::InspectionRejected,
        inspected.status);
  }
  const SignalQuarantineOfflineReplaySupervisorResult executed =
      supervisor.executeCertifiedRecord(command, audit, inspected.record);
  if (executed.status !=
      SignalQuarantineOfflineReplaySupervisorStatus::Executed) {
    saturatingIncrement(counters_.supervisor_rejections);
    return result(
        PosixSignalQuarantineOfflineReplayBridgeStatus::SupervisorRejected,
        inspected.status, executed);
  }

  saturatingIncrement(counters_.executed);
  return result(PosixSignalQuarantineOfflineReplayBridgeStatus::Executed,
                inspected.status, executed);
}

PosixSignalQuarantineOfflineReplayBridgeResult
PosixSignalQuarantineOfflineReplayBridge::result(
    const PosixSignalQuarantineOfflineReplayBridgeStatus status,
    const PosixSignalQuarantineArchiveInspectionStatus inspection_status,
    const SignalQuarantineOfflineReplaySupervisorResult &supervisor)
    const noexcept {
  return {status, inspection_status, supervisor};
}

void PosixSignalQuarantineOfflineReplayBridge::saturatingIncrement(
    std::uint64_t &value) noexcept {
  if (value != std::numeric_limits<std::uint64_t>::max()) {
    ++value;
  }
}

} // namespace kinetic::signal
