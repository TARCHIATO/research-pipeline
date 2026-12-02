#include "kinetic/signal/SignalQuarantineReplayCandidate.h"

#include <cassert>
#include <cstdint>

namespace {

kinetic::signal::SignalWireFrame makeFrame() noexcept {
  using namespace kinetic::signal;
  SignalPublicationInput input{};
  input.signal.status = PressureSignalStatus::Applied;
  input.signal.regime = PressureRegime::AskDominant;
  input.signal.score = -0.3;
  input.signal.confidence = 0.7;
  input.signal.plan_generation = 30U;
  input.signal.pressure_generation = 20U;
  input.signal.kinetic_sequence = 3U;
  input.pressure.status =
      kinetic::features::MultiHorizonPressureStatus::Applied;
  input.pressure.pressure = -0.3;
  input.pressure.raw_pressure = -0.6;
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

kinetic::signal::SignalQuarantineArchiveRecord
makeRecord(const kinetic::signal::SignalWireFrame &frame,
           const std::uint64_t archive_id) noexcept {
  using namespace kinetic::signal;
  const SignalQuarantineArchiveRequest request =
      makeSignalQuarantineArchiveRequest(4U, 7U, 17U, 2U, 3U, frame);
  SignalQuarantineArchiveRecordBuffer encoded{};
  assert(
      encodeSignalQuarantineArchiveRecord(request, frame, archive_id, encoded)
          .valid());
  SignalQuarantineArchiveRecord record{};
  assert(decodeSignalQuarantineArchiveRecord(encoded, record).valid());
  return record;
}

} // namespace

int main() {
  using namespace kinetic::signal;

  const SignalWireFrame frame = makeFrame();
  const SignalQuarantineArchiveRecord record = makeRecord(frame, 1U);
  SignalQuarantineArchiveAudit audit{};
  assert(audit.begin(9U, 1U, 0U).accepted());
  assert(audit.observe(9U, 0U, record).accepted());
  const SignalQuarantineArchiveAuditResult audited = audit.finish(9U);
  assert(audited.status == SignalQuarantineArchiveAuditStatus::Complete);

  SignalQuarantineReplayCandidateSelector selector{};
  SignalQuarantineArchiveAuditSummary invalid_audit = audited.summary;
  ++invalid_audit.certificate_checksum;
  assert(selector.select(invalid_audit, 9U, 0U, record).status ==
         SignalQuarantineReplaySelectionStatus::InvalidAuditSummary);
  assert(selector.select(audited.summary, 10U, 0U, record).status ==
         SignalQuarantineReplaySelectionStatus::GenerationMismatch);
  assert(selector.select(audited.summary, 9U, 1U, record).status ==
         SignalQuarantineReplaySelectionStatus::IndexOutOfRange);
  const SignalQuarantineArchiveRecord wrong_identity = makeRecord(frame, 2U);
  assert(selector.select(audited.summary, 9U, 0U, wrong_identity).status ==
         SignalQuarantineReplaySelectionStatus::ArchiveIdMismatch);
  SignalQuarantineArchiveRecord invalid_record = record;
  ++invalid_record.receipt.durability_token;
  assert(selector.select(audited.summary, 9U, 0U, invalid_record).status ==
         SignalQuarantineReplaySelectionStatus::RecordRejected);
  assert(selector.nextCandidateSequence() == 1U);

  const SignalQuarantineReplaySelectionResult selected =
      selector.select(audited.summary, 9U, 0U, record);
  assert(selected.selected());
  assert(selected.candidate.candidate_sequence == 1U);
  assert(selected.candidate.scanner_generation == 9U);
  assert(selected.candidate.audit_certificate_checksum ==
         audited.summary.certificate_checksum);
  assert(selected.candidate.record_index == 0U);
  assert(selected.candidate.archive_id == 1U);
  assert(selected.candidate.failed_session_id == 7U);
  assert(selected.candidate.failed_transport_generation == 17U);
  assert(selected.candidate.failed_output_epoch == 2U);
  assert(selected.candidate.recovery_output_epoch == 3U);
  assert(selected.candidate.frame == frame);
  assert(validateSignalQuarantineReplayCandidate(selected.candidate));
  assert(selector.nextCandidateSequence() == 2U);

  SignalQuarantineReplayCandidate changed = selected.candidate;
  ++changed.audit_certificate_checksum;
  assert(!validateSignalQuarantineReplayCandidate(changed));
  changed = selected.candidate;
  ++changed.recovery_output_epoch;
  changed.checksum = signalQuarantineReplayCandidateChecksum(changed);
  assert(!validateSignalQuarantineReplayCandidate(changed));
  changed = selected.candidate;
  changed.frame.back() ^= std::byte{1U};
  changed.checksum = signalQuarantineReplayCandidateChecksum(changed);
  assert(!validateSignalQuarantineReplayCandidate(changed));
  changed = selected.candidate;
  ++changed.checksum;
  assert(!validateSignalQuarantineReplayCandidate(changed));

  const SignalQuarantineReplaySelectionResult second =
      selector.select(audited.summary, 9U, 0U, record);
  assert(second.selected());
  assert(second.candidate.candidate_sequence == 2U);
  assert(second.candidate.checksum != selected.candidate.checksum);
  assert(selector.counters().attempts == 7U);
  assert(selector.counters().selected == 2U);
  assert(selector.counters().invalid_audits == 1U);
  assert(selector.counters().generation_mismatches == 1U);
  assert(selector.counters().index_rejections == 1U);
  assert(selector.counters().archive_id_mismatches == 1U);
  assert(selector.counters().record_rejections == 1U);
  return 0;
}
