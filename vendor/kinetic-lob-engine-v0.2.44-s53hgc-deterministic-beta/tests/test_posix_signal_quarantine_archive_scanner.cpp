#include "kinetic/signal/PosixSignalQuarantineArchive.h"
#include "kinetic/signal/PosixSignalQuarantineArchiveScanner.h"
#include "kinetic/signal/SignalQuarantineArchiveAudit.h"
#include "kinetic/signal/SignalQuarantineReplayCandidate.h"

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <fcntl.h>
#include <unistd.h>

namespace {

kinetic::signal::SignalWireFrame makeFrame() noexcept {
  using namespace kinetic::signal;
  SignalPublicationInput input{};
  input.signal.status = PressureSignalStatus::Applied;
  input.signal.regime = PressureRegime::AskDominant;
  input.signal.score = -0.2;
  input.signal.confidence = 0.8;
  input.signal.plan_generation = 30U;
  input.signal.pressure_generation = 20U;
  input.signal.kinetic_sequence = 3U;
  input.pressure.status =
      kinetic::features::MultiHorizonPressureStatus::Applied;
  input.pressure.pressure = -0.2;
  input.pressure.raw_pressure = -0.4;
  input.pressure.plan_generation = 20U;
  input.pressure.ofi_generation = 10U;
  input.qualified_signal_generation = 30U;
  input.qualified_pressure_generation = 20U;
  input.qualified_ofi_generation = 10U;
  input.evaluation_timestamp_ns = 5U;
  input.publishable_ready = true;
  SignalPublisher publisher{};
  const SignalPublicationResult published = publisher.publish(input);
  assert(published.published());
  SignalWireFrame frame{};
  assert(encodeSignalWireFrame(published.record, frame).valid());
  return frame;
}

int openReadOnly(const char *path) {
  const int descriptor = ::open(path, O_RDONLY);
  assert(descriptor >= 0);
  return descriptor;
}

void appendByte(const char *path) {
  const int descriptor = ::open(path, O_WRONLY | O_APPEND);
  assert(descriptor >= 0);
  const std::byte byte{0xA5};
  assert(::write(descriptor, &byte, 1U) == 1);
  assert(::close(descriptor) == 0);
}

} // namespace

int main() {
  using namespace kinetic::signal;

  const SignalWireFrame frame = makeFrame();
  const SignalQuarantineArchiveRequest first_request =
      makeSignalQuarantineArchiveRequest(1U, 7U, 2U, 1U, 2U, frame);
  const SignalQuarantineArchiveRequest second_request =
      makeSignalQuarantineArchiveRequest(2U, 8U, 3U, 2U, 3U, frame);

  char path[] = "/private/tmp/kinetic-lob-archive-scan-XXXXXX";
  const int writer_descriptor = ::mkstemp(path);
  assert(writer_descriptor >= 0);
  const int writer_flags = ::fcntl(writer_descriptor, F_GETFL, 0);
  assert(writer_flags >= 0);
  assert(::fcntl(writer_descriptor, F_SETFL, writer_flags | O_APPEND) == 0);
  PosixSignalQuarantineArchive archive{};
  assert(archive.replaceDescriptorQuiescent(writer_descriptor));
  assert(archive.persist(first_request, frame).persisted());
  assert(archive.persist(second_request, frame).persisted());
  assert(archive.closeQuiescent());
  assert(::close(writer_descriptor) == 0);

  PosixSignalQuarantineArchiveScanner scanner{};
  const int writable = ::open(path, O_RDWR);
  assert(writable >= 0);
  assert(!scanner.replaceDescriptorQuiescent(writable));
  assert(::close(writable) == 0);
  assert(!scanner.configured());
  assert(scanner.scanNext().status ==
         PosixSignalQuarantineArchiveScanStatus::NotConfigured);

  int reader = openReadOnly(path);
  assert(scanner.replaceDescriptorQuiescent(reader));
  assert(::close(reader) == 0);
  assert(scanner.generation() == 1U);
  assert(scanner.capturedBytes() == 2U * kSignalQuarantineArchiveRecordBytes);
  assert(scanner.completeRecordCount() == 2U);
  assert(scanner.trailingBytes() == 0U);
  SignalQuarantineArchiveAudit audit{};
  assert(audit
             .begin(scanner.generation(), scanner.completeRecordCount(),
                    scanner.trailingBytes())
             .accepted());

  const PosixSignalQuarantineArchiveScanResult first = scanner.scanNext();
  assert(first.ready());
  assert(first.record_index == 0U);
  assert(first.byte_offset == 0U);
  assert(first.record.receipt.archive_id == 1U);
  assert(first.record.request.quarantine_sequence == 1U);
  assert(first.record.frame == frame);
  assert(audit.observe(first.generation, first.record_index, first.record)
             .accepted());
  const PosixSignalQuarantineArchiveScanResult second = scanner.scanNext();
  assert(second.ready());
  assert(second.record_index == 1U);
  assert(second.byte_offset == kSignalQuarantineArchiveRecordBytes);
  assert(second.record.receipt.archive_id == 2U);
  assert(second.record.request.quarantine_sequence == 2U);
  assert(audit.observe(second.generation, second.record_index, second.record)
             .accepted());
  const PosixSignalQuarantineArchiveScanResult end = scanner.scanNext();
  assert(end.status == PosixSignalQuarantineArchiveScanStatus::EndOfArchive);
  assert(end.record_index == 2U);
  const SignalQuarantineArchiveAuditResult audited =
      audit.finish(end.generation);
  assert(audited.status == SignalQuarantineArchiveAuditStatus::Complete);
  assert(audited.summary.accepted_records == 2U);
  const PosixSignalQuarantineArchiveInspectionResult inspected_second =
      scanner.inspectAt(audited.summary, 1U);
  assert(inspected_second.ready());
  assert(inspected_second.record_index == 1U);
  assert(inspected_second.record.receipt.archive_id == 2U);
  SignalQuarantineReplayCandidateSelector selector{};
  const SignalQuarantineReplaySelectionResult replay_candidate =
      selector.select(audited.summary, inspected_second.generation,
                      inspected_second.record_index, inspected_second.record);
  assert(replay_candidate.selected());
  assert(replay_candidate.candidate.archive_id == 2U);
  assert(validateSignalQuarantineReplayCandidate(replay_candidate.candidate));
  const PosixSignalQuarantineArchiveInspectionResult inspected_first =
      scanner.inspectAt(audited.summary, 0U);
  assert(inspected_first.ready());
  assert(inspected_first.record.receipt.archive_id == 1U);
  assert(scanner.nextRecordIndex() == 2U);
  assert(scanner.inspectAt(audited.summary, 2U).status ==
         PosixSignalQuarantineArchiveInspectionStatus::IndexOutOfRange);
  SignalQuarantineArchiveAuditSummary changed_audit = audited.summary;
  ++changed_audit.certificate_checksum;
  assert(scanner.inspectAt(changed_audit, 0U).status ==
         PosixSignalQuarantineArchiveInspectionStatus::InvalidAuditSummary);
  changed_audit = audited.summary;
  ++changed_audit.scanner_generation;
  changed_audit.certificate_checksum =
      signalQuarantineArchiveAuditSummaryChecksum(changed_audit);
  assert(validateSignalQuarantineArchiveAuditSummary(changed_audit));
  assert(scanner.inspectAt(changed_audit, 0U).status ==
         PosixSignalQuarantineArchiveInspectionStatus::GenerationMismatch);
  changed_audit = audited.summary;
  changed_audit.expected_records = 1U;
  changed_audit.accepted_records = 1U;
  changed_audit.last_archive_id = 1U;
  changed_audit.certificate_checksum =
      signalQuarantineArchiveAuditSummaryChecksum(changed_audit);
  assert(validateSignalQuarantineArchiveAuditSummary(changed_audit));
  assert(scanner.inspectAt(changed_audit, 0U).status ==
         PosixSignalQuarantineArchiveInspectionStatus::ArchiveShapeMismatch);
  assert(scanner.nextRecordIndex() == 2U);
  assert(scanner.counters().records_ready == 2U);
  assert(scanner.counters().clean_ends == 1U);
  assert(scanner.counters().inspections_ready == 2U);
  assert(scanner.closeQuiescent());
  assert(scanner.inspectAt(audited.summary, 0U).status ==
         PosixSignalQuarantineArchiveInspectionStatus::NotConfigured);

  appendByte(path);
  reader = openReadOnly(path);
  assert(scanner.replaceDescriptorQuiescent(reader));
  assert(::close(reader) == 0);
  assert(scanner.completeRecordCount() == 2U);
  assert(scanner.trailingBytes() == 1U);
  assert(scanner.scanNext().ready());
  assert(scanner.scanNext().ready());
  const PosixSignalQuarantineArchiveScanResult partial = scanner.scanNext();
  assert(partial.status == PosixSignalQuarantineArchiveScanStatus::PartialTail);
  assert(partial.record_index == 2U);
  assert(partial.trailing_bytes == 1U);
  assert(scanner.faulted());
  assert(scanner.scanNext().status ==
         PosixSignalQuarantineArchiveScanStatus::Faulted);
  assert(scanner.closeQuiescent());

  assert(::truncate(path, static_cast<off_t>(
                              2U * kSignalQuarantineArchiveRecordBytes)) == 0);
  const int corruptor = ::open(path, O_RDWR);
  assert(corruptor >= 0);
  const off_t corrupt_offset =
      static_cast<off_t>(2U * kSignalQuarantineArchiveRecordBytes - 1U);
  std::byte original{};
  assert(::pread(corruptor, &original, 1U, corrupt_offset) == 1);
  const std::byte corrupted = original ^ std::byte{1U};
  assert(::pwrite(corruptor, &corrupted, 1U, corrupt_offset) == 1);
  assert(::close(corruptor) == 0);
  reader = openReadOnly(path);
  assert(scanner.replaceDescriptorQuiescent(reader));
  assert(::close(reader) == 0);
  assert(scanner.scanNext().ready());
  const PosixSignalQuarantineArchiveScanResult rejected = scanner.scanNext();
  assert(rejected.status ==
         PosixSignalQuarantineArchiveScanStatus::DecodeRejected);
  assert(rejected.codec_status ==
         SignalQuarantineArchiveRecordStatus::ChecksumMismatch);
  assert(rejected.record_index == 1U);
  assert(scanner.nextRecordIndex() == 1U);
  assert(scanner.closeQuiescent());

  const int restorer = ::open(path, O_RDWR);
  assert(restorer >= 0);
  assert(::pwrite(restorer, &original, 1U, corrupt_offset) == 1);
  assert(::close(restorer) == 0);
  reader = openReadOnly(path);
  assert(scanner.replaceDescriptorQuiescent(reader));
  assert(::close(reader) == 0);
  appendByte(path);
  const PosixSignalQuarantineArchiveScanResult changed = scanner.scanNext();
  assert(changed.status ==
         PosixSignalQuarantineArchiveScanStatus::ArchiveChanged);
  assert(changed.record_index == 0U);
  assert(scanner.nextRecordIndex() == 0U);
  assert(scanner.counters().partial_tails == 1U);
  assert(scanner.counters().decode_rejections == 1U);
  assert(scanner.counters().archive_changes == 1U);
  assert(scanner.counters().descriptor_rejections == 1U);

  assert(scanner.closeQuiescent());
  assert(::unlink(path) == 0);
  return 0;
}
