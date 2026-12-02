#include "kinetic/signal/PosixSignalQuarantineArchive.h"
#include "kinetic/signal/PosixSignalQuarantineOfflineReplayBridge.h"

#include <array>
#include <cassert>
#include <cstdint>
#include <fcntl.h>
#include <unistd.h>

namespace {

kinetic::signal::SignalPublicationInput
makeInput(const std::uint64_t sequence, const std::uint64_t timestamp,
          const kinetic::signal::PressureRegime regime,
          const double score) noexcept {
  using namespace kinetic::signal;
  SignalPublicationInput input{};
  input.signal.status = PressureSignalStatus::Applied;
  input.signal.regime = regime;
  input.signal.score = score;
  input.signal.confidence = 0.8;
  input.signal.plan_generation = 30U;
  input.signal.pressure_generation = 20U;
  input.signal.kinetic_sequence = sequence;
  input.pressure.status =
      kinetic::features::MultiHorizonPressureStatus::Applied;
  input.pressure.pressure = score;
  input.pressure.raw_pressure = score * 2.0;
  input.pressure.plan_generation = 20U;
  input.pressure.ofi_generation = 10U;
  input.qualified_signal_generation = 30U;
  input.qualified_pressure_generation = 20U;
  input.qualified_ofi_generation = 10U;
  input.evaluation_timestamp_ns = timestamp;
  input.publishable_ready = true;
  return input;
}

struct Evidence final {
  std::uint64_t audit_checksum{};
  std::array<std::uint64_t, 2U> outcome_checksums{};
  std::array<std::uint64_t, 2U> chain_checksums{};
  std::uint64_t transcript_checksum{};
};

Evidence runWorkflow(const char *path, const bool exercise_rejections) {
  using namespace kinetic::signal;
  const int reader = ::open(path, O_RDONLY);
  assert(reader >= 0);
  PosixSignalQuarantineArchiveScanner scanner{};
  assert(scanner.replaceDescriptorQuiescent(reader));
  assert(::close(reader) == 0);
  SignalQuarantineArchiveAudit audit_builder{};
  assert(audit_builder
             .begin(scanner.generation(), scanner.completeRecordCount(),
                    scanner.trailingBytes())
             .accepted());
  for (std::uint64_t index = 0U; index < 2U; ++index) {
    const PosixSignalQuarantineArchiveScanResult scanned = scanner.scanNext();
    assert(scanned.ready());
    assert(
        audit_builder
            .observe(scanned.generation, scanned.record_index, scanned.record)
            .accepted());
  }
  assert(scanner.scanNext().status ==
         PosixSignalQuarantineArchiveScanStatus::EndOfArchive);
  const SignalQuarantineArchiveAuditResult audited =
      audit_builder.finish(scanner.generation());
  assert(audited.status == SignalQuarantineArchiveAuditStatus::Complete);

  const SignalQuarantineReplayPolicy policy =
      makeSignalQuarantineReplayPolicy(1U, 100U, 1000U);
  const SignalQuarantineOfflineReplaySessionConfig session_config =
      makeSignalQuarantineOfflineReplaySessionConfig(1U, 200U, 300U, 2U);
  SignalQuarantineOfflineReplaySupervisor supervisor{};
  const SignalQuarantineOfflineReplayCommand activate =
      makeSignalQuarantineOfflineReplayActivateCommand(1U, 400U, policy,
                                                       session_config);
  assert(supervisor.activate(activate, policy, session_config).accepted());
  PosixSignalQuarantineOfflineReplayBridge bridge{};

  const SignalQuarantineOfflineReplayCommand first_command =
      makeSignalQuarantineOfflineReplayExecuteCommand(
          2U, 400U, policy, session_config, scanner.generation(),
          audited.summary.certificate_checksum, 0U, 100U, 110U, 200U);
  if (exercise_rejections) {
    const SignalQuarantineOfflineReplayCommand seal_as_execute =
        makeSignalQuarantineOfflineReplaySealCommand(2U, 400U, policy,
                                                     session_config);
    assert(bridge.execute(scanner, supervisor, audited.summary, seal_as_execute)
               .status ==
           PosixSignalQuarantineOfflineReplayBridgeStatus::InvalidCommand);
    SignalQuarantineArchiveAuditSummary invalid_audit = audited.summary;
    ++invalid_audit.certificate_checksum;
    assert(bridge.execute(scanner, supervisor, invalid_audit, first_command)
               .status ==
           PosixSignalQuarantineOfflineReplayBridgeStatus::InvalidAuditSummary);
    const SignalQuarantineOfflineReplayCommand wrong_generation =
        makeSignalQuarantineOfflineReplayExecuteCommand(
            2U, 400U, policy, session_config, scanner.generation() + 1U,
            audited.summary.certificate_checksum, 0U, 100U, 110U, 200U);
    assert(
        bridge.execute(scanner, supervisor, audited.summary, wrong_generation)
            .status == PosixSignalQuarantineOfflineReplayBridgeStatus::
                           ScannerGenerationMismatch);
    const SignalQuarantineOfflineReplayCommand wrong_certificate =
        makeSignalQuarantineOfflineReplayExecuteCommand(
            2U, 400U, policy, session_config, scanner.generation(),
            audited.summary.certificate_checksum + 1U, 0U, 100U, 110U, 200U);
    assert(
        bridge.execute(scanner, supervisor, audited.summary, wrong_certificate)
            .status ==
        PosixSignalQuarantineOfflineReplayBridgeStatus::ArchiveShapeMismatch);
    const SignalQuarantineOfflineReplayCommand out_of_range =
        makeSignalQuarantineOfflineReplayExecuteCommand(
            2U, 400U, policy, session_config, scanner.generation(),
            audited.summary.certificate_checksum, 2U, 100U, 110U, 200U);
    assert(bridge.execute(scanner, supervisor, audited.summary, out_of_range)
               .status ==
           PosixSignalQuarantineOfflineReplayBridgeStatus::InspectionRejected);
    assert(supervisor.lastCommandSequence() == 1U);
  }

  Evidence evidence{};
  evidence.audit_checksum = audited.summary.certificate_checksum;
  const PosixSignalQuarantineOfflineReplayBridgeResult first =
      bridge.execute(scanner, supervisor, audited.summary, first_command);
  assert(first.executed());
  assert(first.inspection_status ==
         PosixSignalQuarantineArchiveInspectionStatus::RecordReady);
  evidence.outcome_checksums[0U] = first.supervisor.outcome.checksum;
  evidence.chain_checksums[0U] = first.supervisor.entry.chain_checksum;

  const SignalQuarantineOfflineReplayCommand second_command =
      makeSignalQuarantineOfflineReplayExecuteCommand(
          3U, 400U, policy, session_config, scanner.generation(),
          audited.summary.certificate_checksum, 1U, 201U, 210U, 300U);
  const PosixSignalQuarantineOfflineReplayBridgeResult second =
      bridge.execute(scanner, supervisor, audited.summary, second_command);
  assert(second.executed());
  evidence.outcome_checksums[1U] = second.supervisor.outcome.checksum;
  evidence.chain_checksums[1U] = second.supervisor.entry.chain_checksum;
  assert(scanner.nextRecordIndex() == 2U);

  const SignalQuarantineOfflineReplayCommand seal =
      makeSignalQuarantineOfflineReplaySealCommand(4U, 400U, policy,
                                                   session_config);
  const SignalQuarantineOfflineReplaySupervisorResult sealed =
      supervisor.seal(seal);
  assert(sealed.status ==
         SignalQuarantineOfflineReplaySupervisorStatus::Sealed);
  evidence.transcript_checksum = sealed.summary.checksum;
  assert(sealed.summary.rolling_checksum == evidence.chain_checksums[1U]);
  assert(bridge.counters().executed == 2U);
  assert(supervisor.counters().internal_faults == 0U);
  assert(scanner.closeQuiescent());
  return evidence;
}

} // namespace

int main() {
  using namespace kinetic::signal;
  SignalPublisher publisher{};
  const SignalPublicationResult first =
      publisher.publish(makeInput(1U, 10U, PressureRegime::BidDominant, 0.25));
  assert(first.published());
  SignalWireFrame first_frame{};
  assert(encodeSignalWireFrame(first.record, first_frame).valid());
  assert(publisher.advanceOutputEpochQuiescent());
  const SignalPublicationResult second =
      publisher.publish(makeInput(2U, 20U, PressureRegime::AskDominant, -0.5));
  assert(second.published());
  SignalWireFrame second_frame{};
  assert(encodeSignalWireFrame(second.record, second_frame).valid());

  char path[] = "/private/tmp/kinetic-lob-offline-bridge-XXXXXX";
  const int writer = ::mkstemp(path);
  assert(writer >= 0);
  const int flags = ::fcntl(writer, F_GETFL, 0);
  assert(flags >= 0);
  assert(::fcntl(writer, F_SETFL, flags | O_APPEND) == 0);
  PosixSignalQuarantineArchive archive{};
  assert(archive.replaceDescriptorQuiescent(writer));
  const SignalQuarantineArchiveRequest first_request =
      makeSignalQuarantineArchiveRequest(1U, 7U, 17U, 1U, 2U, first_frame);
  const SignalQuarantineArchiveRequest second_request =
      makeSignalQuarantineArchiveRequest(2U, 8U, 18U, 2U, 3U, second_frame);
  assert(archive.persist(first_request, first_frame).persisted());
  assert(archive.persist(second_request, second_frame).persisted());
  assert(archive.closeQuiescent());
  assert(::close(writer) == 0);

  const Evidence first_run = runWorkflow(path, true);
  const Evidence second_run = runWorkflow(path, false);
  assert(first_run.audit_checksum == second_run.audit_checksum);
  assert(first_run.outcome_checksums == second_run.outcome_checksums);
  assert(first_run.chain_checksums == second_run.chain_checksums);
  assert(first_run.transcript_checksum == second_run.transcript_checksum);
  assert(::unlink(path) == 0);
  return 0;
}
