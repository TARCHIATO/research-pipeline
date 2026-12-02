#include "kinetic/signal/PosixSignalQuarantineArchive.h"
#include "kinetic/signal/PosixSignalQuarantineArchiveScanner.h"
#include "kinetic/signal/PosixSignalQuarantineOfflineTranscriptArchive.h"
#include "kinetic/signal/PosixSignalQuarantineOfflineTranscriptVerifier.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

kinetic::signal::SignalPublicationInput makeInput(
    const std::uint64_t kinetic_sequence, const std::uint64_t timestamp_ns,
    const kinetic::signal::PressureRegime regime, const double score) noexcept {
  using namespace kinetic::signal;
  SignalPublicationInput input{};
  input.signal.status = PressureSignalStatus::Applied;
  input.signal.regime = regime;
  input.signal.score = score;
  input.signal.confidence = 0.8;
  input.signal.plan_generation = 30U;
  input.signal.pressure_generation = 20U;
  input.signal.kinetic_sequence = kinetic_sequence;
  input.pressure.status =
      kinetic::features::MultiHorizonPressureStatus::Applied;
  input.pressure.pressure = score;
  input.pressure.raw_pressure = score * 2.0;
  input.pressure.plan_generation = 20U;
  input.pressure.ofi_generation = 10U;
  input.qualified_signal_generation = 30U;
  input.qualified_pressure_generation = 20U;
  input.qualified_ofi_generation = 10U;
  input.evaluation_timestamp_ns = timestamp_ns;
  input.publishable_ready = true;
  return input;
}

struct ValidationEvidence final {
  kinetic::signal::SignalQuarantineArchiveAuditSummary audit{};
  kinetic::signal::SignalQuarantineOfflineReplayTranscriptSummary transcript{};
  kinetic::signal::SignalQuarantineOfflineTranscriptFrame transcript_frame{};
  std::array<std::uint64_t, 2U> outcome_checksums{};
  std::array<std::uint64_t, 2U> chain_checksums{};
  std::size_t transcript_bytes{};
  std::uint64_t transcript_wire_checksum{};
};

ValidationEvidence validateArchive(const char *path) {
  using namespace kinetic::signal;
  const int reader_descriptor = ::open(path, O_RDONLY);
  assert(reader_descriptor >= 0);
  PosixSignalQuarantineArchiveScanner scanner{};
  assert(scanner.replaceDescriptorQuiescent(reader_descriptor));
  assert(::close(reader_descriptor) == 0);
  assert(scanner.generation() == 1U);
  assert(scanner.completeRecordCount() == 2U);
  assert(scanner.trailingBytes() == 0U);

  SignalQuarantineArchiveAudit audit{};
  assert(audit
             .begin(scanner.generation(), scanner.completeRecordCount(),
                    scanner.trailingBytes())
             .accepted());
  for (std::uint64_t index = 0U; index < 2U; ++index) {
    const PosixSignalQuarantineArchiveScanResult scanned = scanner.scanNext();
    assert(scanned.ready());
    assert(scanned.record_index == index);
    assert(scanned.record.receipt.archive_id == index + 1U);
    assert(audit.observe(scanned.generation, index, scanned.record).accepted());
  }
  const PosixSignalQuarantineArchiveScanResult end = scanner.scanNext();
  assert(end.status == PosixSignalQuarantineArchiveScanStatus::EndOfArchive);
  const SignalQuarantineArchiveAuditResult audited =
      audit.finish(scanner.generation());
  assert(audited.status == SignalQuarantineArchiveAuditStatus::Complete);
  assert(validateSignalQuarantineArchiveAuditSummary(audited.summary));

  const SignalQuarantineReplayPolicy policy =
      makeSignalQuarantineReplayPolicy(1U, 1001U, 1000U);
  SignalQuarantineReplayCandidateSelector selector{};
  SignalQuarantineReplayAuthorizationGate authorization_gate{};
  assert(authorization_gate.activatePolicyQuiescent(policy).accepted());
  SignalQuarantineOfflineReplaySession session{};
  const SignalQuarantineOfflineReplaySessionConfig session_config =
      makeSignalQuarantineOfflineReplaySessionConfig(1U, 2001U, 3001U, 2U);
  assert(session.activateQuiescent(session_config).accepted());

  ValidationEvidence evidence{};
  evidence.audit = audited.summary;
  for (std::uint64_t index = 0U; index < 2U; ++index) {
    const PosixSignalQuarantineArchiveInspectionResult inspected =
        scanner.inspectAt(audited.summary, index);
    assert(inspected.ready());
    assert(inspected.record_index == index);
    const SignalQuarantineReplaySelectionResult selected = selector.select(
        audited.summary, inspected.generation, index, inspected.record);
    assert(selected.selected());

    const std::uint64_t command_id = index + 1U;
    const SignalQuarantineReplayAuthorizationResult issued =
        authorization_gate.issue(selected.candidate, command_id, 3001U,
                                 100U + command_id, 500U + command_id);
    assert(issued.status ==
           SignalQuarantineReplayAuthorizationStatus::AuthorizationIssued);
    const SignalQuarantineReplayAuthorizationResult claimed =
        authorization_gate.claim(selected.candidate, issued.authorization,
                                 200U + command_id);
    assert(claimed.status ==
           SignalQuarantineReplayAuthorizationStatus::PermitClaimed);
    const SignalQuarantineOfflineReplaySessionResult executed = session.execute(
        policy, selected.candidate, claimed.authorization, claimed.permit);
    assert(executed.status ==
           SignalQuarantineOfflineReplaySessionStatus::Executed);
    assert(executed.outcome.archive_id == index + 1U);
    assert(executed.outcome.source_output_epoch == index + 1U);
    assert(executed.outcome.failed_output_epoch == index + 1U);
    assert(executed.outcome.recovery_output_epoch == index + 2U);
    evidence.outcome_checksums[index] = executed.outcome.checksum;
    evidence.chain_checksums[index] = executed.entry.chain_checksum;
  }

  const SignalQuarantineOfflineReplaySessionResult sealed = session.seal();
  assert(sealed.status == SignalQuarantineOfflineReplaySessionStatus::Sealed);
  assert(
      validateSignalQuarantineOfflineReplayTranscriptSummary(sealed.summary));
  assert(sealed.summary.accepted_entries == 2U);
  assert(sealed.summary.rolling_checksum == evidence.chain_checksums[1U]);
  evidence.transcript = sealed.summary;
  const SignalQuarantineOfflineTranscriptCodecResult encoded_transcript =
      encodeSignalQuarantineOfflineTranscript(session,
                                              evidence.transcript_frame);
  assert(encoded_transcript.valid());
  evidence.transcript_bytes = encoded_transcript.bytes;
  evidence.transcript_wire_checksum = encoded_transcript.wire_checksum;
  assert(scanner.nextRecordIndex() == 2U);
  assert(scanner.closeQuiescent());
  return evidence;
}

} // namespace

int main() {
  using namespace kinetic::signal;
  SignalPublisher publisher{};
  const SignalPublicationResult first_publication =
      publisher.publish(makeInput(1U, 10U, PressureRegime::BidDominant, 0.25));
  assert(first_publication.published());
  SignalWireFrame first_frame{};
  assert(encodeSignalWireFrame(first_publication.record, first_frame).valid());
  assert(publisher.advanceOutputEpochQuiescent());
  const SignalPublicationResult second_publication =
      publisher.publish(makeInput(2U, 20U, PressureRegime::AskDominant, -0.5));
  assert(second_publication.published());
  SignalWireFrame second_frame{};
  assert(
      encodeSignalWireFrame(second_publication.record, second_frame).valid());
  assert(first_publication.record.output_epoch == 1U);
  assert(second_publication.record.output_epoch == 2U);

  const SignalQuarantineArchiveRequest first_request =
      makeSignalQuarantineArchiveRequest(1U, 7U, 17U, 1U, 2U, first_frame);
  const SignalQuarantineArchiveRequest second_request =
      makeSignalQuarantineArchiveRequest(2U, 8U, 18U, 2U, 3U, second_frame);
  char path[] = "/private/tmp/kinetic-lob-offline-replay-XXXXXX";
  const int writer_descriptor = ::mkstemp(path);
  assert(writer_descriptor >= 0);
  const int flags = ::fcntl(writer_descriptor, F_GETFL, 0);
  assert(flags >= 0);
  assert(::fcntl(writer_descriptor, F_SETFL, flags | O_APPEND) == 0);
  PosixSignalQuarantineArchive archive{};
  assert(archive.replaceDescriptorQuiescent(writer_descriptor));
  assert(archive.persist(first_request, first_frame).persisted());
  assert(archive.persist(second_request, second_frame).persisted());
  assert(archive.closeQuiescent());
  struct stat metadata{};
  assert(::fstat(writer_descriptor, &metadata) == 0);
  assert(static_cast<std::size_t>(metadata.st_size) ==
         2U * kSignalQuarantineArchiveRecordBytes);
  assert(::close(writer_descriptor) == 0);

  const ValidationEvidence first = validateArchive(path);
  const ValidationEvidence repeated = validateArchive(path);
  assert(first.audit.certificate_checksum ==
         repeated.audit.certificate_checksum);
  assert(first.outcome_checksums == repeated.outcome_checksums);
  assert(first.chain_checksums == repeated.chain_checksums);
  assert(first.transcript.checksum == repeated.transcript.checksum);
  assert(first.transcript.rolling_checksum ==
         repeated.transcript.rolling_checksum);
  assert(first.transcript_bytes == repeated.transcript_bytes);
  assert(first.transcript_wire_checksum == repeated.transcript_wire_checksum);
  assert(std::equal(first.transcript_frame.begin(),
                    first.transcript_frame.begin() + first.transcript_bytes,
                    repeated.transcript_frame.begin()));

  char transcript_path[] =
      "/private/tmp/kinetic-lob-offline-transcript-e2e-XXXXXX";
  const int transcript_writer = ::mkstemp(transcript_path);
  assert(transcript_writer >= 0);
  const int transcript_flags = ::fcntl(transcript_writer, F_GETFL, 0);
  assert(transcript_flags >= 0);
  assert(::fcntl(transcript_writer, F_SETFL, transcript_flags | O_APPEND) == 0);
  PosixSignalQuarantineOfflineTranscriptArchive transcript_archive{};
  assert(transcript_archive.replaceDescriptorQuiescent(transcript_writer));
  const auto persisted = transcript_archive.persist(first.transcript_frame,
                                                    first.transcript_bytes);
  assert(persisted.persisted());
  assert(
      validatePosixSignalQuarantineOfflineTranscriptReceipt(persisted.receipt));
  assert(transcript_archive.closeQuiescent());
  assert(::close(transcript_writer) == 0);

  const int transcript_reader = ::open(transcript_path, O_RDONLY);
  assert(transcript_reader >= 0);
  PosixSignalQuarantineOfflineTranscriptVerifier verifier{};
  assert(verifier.replaceDescriptorQuiescent(transcript_reader));
  assert(::close(transcript_reader) == 0);
  const auto verified = verifier.verify(persisted.receipt);
  assert(verified.verified());
  assert(validateSignalQuarantineOfflineTranscriptArtifact(verified.artifact));
  assert(verified.artifact.summary.checksum == first.transcript.checksum);
  assert(verified.artifact.wire_checksum == first.transcript_wire_checksum);
  assert(verified.artifact.entry_count == 2U);
  assert(verified.artifact.entries[1U].chain_checksum ==
         first.chain_checksums[1U]);

  auto wrong_receipt = persisted.receipt;
  ++wrong_receipt.session_id;
  wrong_receipt.checksum =
      posixSignalQuarantineOfflineTranscriptReceiptChecksum(wrong_receipt);
  assert(verifier.verify(wrong_receipt).status ==
         PosixSignalQuarantineOfflineTranscriptVerifyStatus::ReceiptMismatch);
  assert(!verifier.faulted());

  const int corruptor = ::open(transcript_path, O_WRONLY);
  assert(corruptor >= 0);
  const std::byte invalid_magic{0U};
  assert(::pwrite(corruptor, &invalid_magic, 1U, 0) == 1);
  assert(::close(corruptor) == 0);
  const auto corrupted = verifier.verify(persisted.receipt);
  assert(corrupted.status ==
         PosixSignalQuarantineOfflineTranscriptVerifyStatus::DecodeRejected);
  assert(verifier.faulted());
  assert(verifier.verify(persisted.receipt).status ==
         PosixSignalQuarantineOfflineTranscriptVerifyStatus::Faulted);
  assert(verifier.closeQuiescent());
  assert(::unlink(transcript_path) == 0);
  assert(::unlink(path) == 0);
  return 0;
}
