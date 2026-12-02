#include "kinetic/signal/SignalQuarantineArchiveAudit.h"

#include <cassert>
#include <cstdint>

namespace {

kinetic::signal::SignalWireFrame makeFrame() noexcept {
  using namespace kinetic::signal;
  SignalPublicationInput input{};
  input.signal.status = PressureSignalStatus::Applied;
  input.signal.regime = PressureRegime::BidDominant;
  input.signal.score = 0.4;
  input.signal.confidence = 0.6;
  input.signal.plan_generation = 30U;
  input.signal.pressure_generation = 20U;
  input.signal.kinetic_sequence = 3U;
  input.pressure.status =
      kinetic::features::MultiHorizonPressureStatus::Applied;
  input.pressure.pressure = 0.4;
  input.pressure.raw_pressure = 0.8;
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
           const std::uint64_t archive_id,
           const std::uint64_t quarantine_sequence,
           const std::uint64_t failed_session_id,
           const std::uint64_t failed_output_epoch) noexcept {
  using namespace kinetic::signal;
  const SignalQuarantineArchiveRequest request =
      makeSignalQuarantineArchiveRequest(
          quarantine_sequence, failed_session_id, failed_session_id + 10U,
          failed_output_epoch, failed_output_epoch + 1U, frame);
  SignalQuarantineArchiveRecordBuffer encoded{};
  assert(
      encodeSignalQuarantineArchiveRecord(request, frame, archive_id, encoded)
          .valid());
  SignalQuarantineArchiveRecord decoded{};
  assert(decodeSignalQuarantineArchiveRecord(encoded, decoded).valid());
  return decoded;
}

} // namespace

int main() {
  using namespace kinetic::signal;

  const SignalWireFrame frame = makeFrame();
  const SignalQuarantineArchiveRecord first = makeRecord(frame, 1U, 4U, 7U, 1U);
  const SignalQuarantineArchiveRecord second =
      makeRecord(frame, 2U, 1U, 8U, 2U);

  SignalQuarantineArchiveAudit audit{};
  assert(audit.begin(0U, 2U, 0U).status ==
         SignalQuarantineArchiveAuditStatus::InvalidStart);
  assert(audit.begin(1U, 2U, kSignalQuarantineArchiveRecordBytes).status ==
         SignalQuarantineArchiveAuditStatus::InvalidStart);
  assert(audit.begin(3U, 2U, 0U).status ==
         SignalQuarantineArchiveAuditStatus::Started);
  assert(audit.begin(3U, 2U, 0U).status ==
         SignalQuarantineArchiveAuditStatus::AlreadyActive);
  assert(audit.finish(3U).status ==
         SignalQuarantineArchiveAuditStatus::Incomplete);
  assert(audit.active());
  assert(audit.observe(3U, 0U, first).status ==
         SignalQuarantineArchiveAuditStatus::RecordAccepted);
  assert(audit.observe(3U, 1U, second).status ==
         SignalQuarantineArchiveAuditStatus::RecordAccepted);
  const SignalQuarantineArchiveAuditResult complete = audit.finish(3U);
  assert(complete.status == SignalQuarantineArchiveAuditStatus::Complete);
  assert(complete.summary.complete);
  assert(complete.summary.accepted_records == 2U);
  assert(complete.summary.first_archive_id == 1U);
  assert(complete.summary.last_archive_id == 2U);
  assert(complete.summary.first_quarantine_sequence == 4U);
  assert(complete.summary.last_quarantine_sequence == 1U);
  assert(complete.summary.first_failed_session_id == 7U);
  assert(complete.summary.last_failed_session_id == 8U);
  assert(complete.summary.rolling_checksum != 0U);
  assert(complete.summary.certificate_checksum != 0U);
  assert(validateSignalQuarantineArchiveAuditSummary(complete.summary));
  const std::uint64_t stable_checksum = complete.summary.rolling_checksum;
  SignalQuarantineArchiveAuditSummary changed_summary = complete.summary;
  ++changed_summary.expected_records;
  assert(!validateSignalQuarantineArchiveAuditSummary(changed_summary));
  changed_summary = complete.summary;
  ++changed_summary.rolling_checksum;
  assert(!validateSignalQuarantineArchiveAuditSummary(changed_summary));
  changed_summary = complete.summary;
  changed_summary.complete = false;
  assert(!validateSignalQuarantineArchiveAuditSummary(changed_summary));
  assert(audit.observe(3U, 2U, second).status ==
         SignalQuarantineArchiveAuditStatus::NotActive);

  audit.resetQuiescent();
  assert(audit.begin(3U, 2U, 0U).accepted());
  assert(audit.observe(3U, 0U, first).accepted());
  assert(audit.observe(3U, 1U, second).accepted());
  assert(audit.finish(3U).summary.rolling_checksum == stable_checksum);

  audit.resetQuiescent();
  assert(audit.begin(4U, 1U, 0U).accepted());
  assert(audit.observe(4U, 1U, first).status ==
         SignalQuarantineArchiveAuditStatus::RecordIndexMismatch);
  assert(audit.faulted());
  assert(audit.observe(4U, 0U, first).status ==
         SignalQuarantineArchiveAuditStatus::Faulted);

  audit.resetQuiescent();
  assert(audit.begin(5U, 1U, 0U).accepted());
  assert(audit.observe(6U, 0U, first).status ==
         SignalQuarantineArchiveAuditStatus::GenerationMismatch);

  audit.resetQuiescent();
  assert(audit.begin(6U, 1U, 0U).accepted());
  assert(audit.observe(6U, 0U, second).status ==
         SignalQuarantineArchiveAuditStatus::ArchiveIdMismatch);

  audit.resetQuiescent();
  assert(audit.begin(7U, 1U, 0U).accepted());
  SignalQuarantineArchiveRecord invalid = first;
  ++invalid.receipt.durability_token;
  assert(audit.observe(7U, 0U, invalid).status ==
         SignalQuarantineArchiveAuditStatus::RecordRejected);

  audit.resetQuiescent();
  assert(audit.begin(8U, 0U, 0U).accepted());
  assert(audit.observe(8U, 0U, first).status ==
         SignalQuarantineArchiveAuditStatus::RecordCountExceeded);

  audit.resetQuiescent();
  assert(audit.begin(9U, 1U, 1U).accepted());
  assert(audit.observe(9U, 0U, first).accepted());
  assert(audit.finish(9U).status ==
         SignalQuarantineArchiveAuditStatus::PartialTail);

  audit.resetQuiescent();
  assert(audit.begin(10U, 0U, 0U).accepted());
  const auto empty = audit.finish(10U);
  assert(empty.status == SignalQuarantineArchiveAuditStatus::Complete);
  assert(empty.summary.complete);
  assert(empty.summary.accepted_records == 0U);
  assert(validateSignalQuarantineArchiveAuditSummary(empty.summary));
  assert(audit.counters().completions == 3U);
  assert(audit.counters().archive_id_mismatches == 1U);
  assert(audit.counters().partial_tails == 1U);
  return 0;
}
