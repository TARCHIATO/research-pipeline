#include "kinetic/signal/PosixSignalQuarantineOfflineTranscriptArchive.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

kinetic::signal::SignalQuarantineOfflineReplaySession makeSession() noexcept {
  using namespace kinetic::signal;
  SignalPublicationInput input{};
  input.signal.status = PressureSignalStatus::Applied;
  input.signal.regime = PressureRegime::BidDominant;
  input.signal.score = 0.25;
  input.signal.confidence = 0.8;
  input.signal.plan_generation = 30U;
  input.signal.pressure_generation = 20U;
  input.signal.kinetic_sequence = 3U;
  input.pressure.status =
      kinetic::features::MultiHorizonPressureStatus::Applied;
  input.pressure.pressure = 0.25;
  input.pressure.raw_pressure = 0.5;
  input.pressure.plan_generation = 20U;
  input.pressure.ofi_generation = 10U;
  input.qualified_signal_generation = 30U;
  input.qualified_pressure_generation = 20U;
  input.qualified_ofi_generation = 10U;
  input.evaluation_timestamp_ns = 5U;
  input.publishable_ready = true;
  SignalPublisher publisher{};
  const auto published = publisher.publish(input);
  assert(published.published());
  SignalWireFrame signal_frame{};
  assert(encodeSignalWireFrame(published.record, signal_frame).valid());
  const auto request =
      makeSignalQuarantineArchiveRequest(1U, 7U, 17U, 2U, 3U, signal_frame);
  SignalQuarantineArchiveRecordBuffer encoded_record{};
  assert(encodeSignalQuarantineArchiveRecord(request, signal_frame, 1U,
                                             encoded_record)
             .valid());
  SignalQuarantineArchiveRecord record{};
  assert(decodeSignalQuarantineArchiveRecord(encoded_record, record).valid());
  SignalQuarantineArchiveAudit audit{};
  assert(audit.begin(9U, 1U, 0U).accepted());
  assert(audit.observe(9U, 0U, record).accepted());
  const auto audited = audit.finish(9U);
  assert(audited.status == SignalQuarantineArchiveAuditStatus::Complete);
  SignalQuarantineReplayCandidateSelector selector{};
  const auto selected = selector.select(audited.summary, 9U, 0U, record);
  assert(selected.selected());
  const auto policy = makeSignalQuarantineReplayPolicy(1U, 42U, 100U);
  SignalQuarantineReplayAuthorizationGate gate{};
  assert(gate.activatePolicyQuiescent(policy).accepted());
  const auto issued = gate.issue(selected.candidate, 1U, 55U, 101U, 200U);
  assert(issued.status ==
         SignalQuarantineReplayAuthorizationStatus::AuthorizationIssued);
  const auto claimed =
      gate.claim(selected.candidate, issued.authorization, 150U);
  assert(claimed.status ==
         SignalQuarantineReplayAuthorizationStatus::PermitClaimed);
  SignalQuarantineOfflineReplaySession session{};
  const auto config =
      makeSignalQuarantineOfflineReplaySessionConfig(3U, 100U, 55U, 2U);
  assert(session.activateQuiescent(config).accepted());
  assert(session
             .execute(policy, selected.candidate, claimed.authorization,
                      claimed.permit)
             .status == SignalQuarantineOfflineReplaySessionStatus::Executed);
  assert(session.seal().status ==
         SignalQuarantineOfflineReplaySessionStatus::Sealed);
  return session;
}

} // namespace

int main() {
  using namespace kinetic::signal;
  const auto session = makeSession();
  SignalQuarantineOfflineTranscriptFrame frame{};
  const auto encoded = encodeSignalQuarantineOfflineTranscript(session, frame);
  assert(encoded.valid());

  PosixSignalQuarantineOfflineTranscriptArchive unconfigured{};
  assert(unconfigured.persist(frame, encoded.bytes).status ==
         PosixSignalQuarantineOfflineTranscriptArchiveStatus::NotConfigured);

  char path[] = "/private/tmp/kinetic-lob-offline-transcript-XXXXXX";
  const int descriptor = ::mkstemp(path);
  assert(descriptor >= 0);
  PosixSignalQuarantineOfflineTranscriptArchive archive{};
  assert(!archive.replaceDescriptorQuiescent(descriptor));
  const int flags = ::fcntl(descriptor, F_GETFL, 0);
  assert(flags >= 0);
  assert(::fcntl(descriptor, F_SETFL, flags | O_APPEND) == 0);
  assert(archive.replaceDescriptorQuiescent(descriptor));
  assert(archive.generation() == 1U);

  SignalQuarantineOfflineTranscriptFrame damaged = frame;
  damaged[0U] ^= std::byte{1U};
  const auto invalid = archive.persist(damaged, encoded.bytes);
  assert(
      invalid.status ==
      PosixSignalQuarantineOfflineTranscriptArchiveStatus::InvalidTranscript);
  assert(invalid.codec_status ==
         SignalQuarantineOfflineTranscriptCodecStatus::InvalidMagic);
  struct stat metadata{};
  assert(::fstat(descriptor, &metadata) == 0);
  assert(metadata.st_size == 0);

  const auto persisted = archive.persist(frame, encoded.bytes);
  assert(persisted.persisted());
  assert(persisted.committed_bytes == encoded.bytes);
  assert(
      validatePosixSignalQuarantineOfflineTranscriptReceipt(persisted.receipt));
  assert(persisted.receipt.archive_generation == archive.generation());
  assert(persisted.receipt.transcript_generation ==
         session.summary().generation);
  assert(persisted.receipt.session_id == session.summary().session_id);
  assert(persisted.receipt.target_run_id == session.summary().target_run_id);
  assert(persisted.receipt.transcript_summary_checksum ==
         session.summary().checksum);
  assert(persisted.receipt.wire_checksum == encoded.wire_checksum);
  assert(archive.hasPersisted());
  assert(::fstat(descriptor, &metadata) == 0);
  assert(static_cast<std::size_t>(metadata.st_size) == encoded.bytes);
  std::array<std::byte, kSignalQuarantineOfflineTranscriptMaximumBytes>
      stored{};
  assert(::pread(descriptor, stored.data(), encoded.bytes, 0) ==
         static_cast<ssize_t>(encoded.bytes));
  assert(
      std::equal(frame.begin(), frame.begin() + encoded.bytes, stored.begin()));

  assert(archive.persist(frame, encoded.bytes).status ==
         PosixSignalQuarantineOfflineTranscriptArchiveStatus::AlreadyPersisted);
  assert(archive.counters().persisted == 1U);
  assert(archive.counters().invalid_transcripts == 1U);
  assert(archive.counters().duplicate_rejections == 1U);
  assert(archive.closeQuiescent());
  assert(!archive.replaceDescriptorQuiescent(descriptor));
  assert(::close(descriptor) == 0);
  assert(::unlink(path) == 0);
  return 0;
}
