#include "kinetic/signal/SignalQuarantineOfflineTranscriptCodec.h"

#include <algorithm>
#include <cassert>

namespace {

struct ReplayInput final {
  kinetic::signal::SignalQuarantineReplayCandidate candidate{};
  kinetic::signal::SignalQuarantineReplayAuthorization authorization{};
  kinetic::signal::SignalQuarantineReplayPermit permit{};
};

struct Fixture final {
  kinetic::signal::SignalQuarantineReplayPolicy policy{};
  ReplayInput input{};
};

Fixture makeFixture() noexcept {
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
  const SignalPublicationResult published = publisher.publish(input);
  assert(published.published());
  SignalWireFrame frame{};
  assert(encodeSignalWireFrame(published.record, frame).valid());
  const SignalQuarantineArchiveRequest request =
      makeSignalQuarantineArchiveRequest(1U, 7U, 17U, 2U, 3U, frame);
  SignalQuarantineArchiveRecordBuffer encoded{};
  assert(
      encodeSignalQuarantineArchiveRecord(request, frame, 1U, encoded).valid());
  SignalQuarantineArchiveRecord record{};
  assert(decodeSignalQuarantineArchiveRecord(encoded, record).valid());
  SignalQuarantineArchiveAudit audit{};
  assert(audit.begin(9U, 1U, 0U).accepted());
  assert(audit.observe(9U, 0U, record).accepted());
  const SignalQuarantineArchiveAuditResult audited = audit.finish(9U);
  assert(audited.status == SignalQuarantineArchiveAuditStatus::Complete);

  Fixture fixture{};
  fixture.policy = makeSignalQuarantineReplayPolicy(1U, 42U, 100U);
  SignalQuarantineReplayCandidateSelector selector{};
  const auto selected = selector.select(audited.summary, 9U, 0U, record);
  assert(selected.selected());
  SignalQuarantineReplayAuthorizationGate gate{};
  assert(gate.activatePolicyQuiescent(fixture.policy).accepted());
  const auto issued = gate.issue(selected.candidate, 1U, 55U, 101U, 200U);
  assert(issued.status ==
         SignalQuarantineReplayAuthorizationStatus::AuthorizationIssued);
  const auto claimed =
      gate.claim(selected.candidate, issued.authorization, 150U);
  assert(claimed.status ==
         SignalQuarantineReplayAuthorizationStatus::PermitClaimed);
  fixture.input = {selected.candidate, claimed.authorization, claimed.permit};
  return fixture;
}

kinetic::signal::SignalQuarantineOfflineReplaySession makeSession() noexcept {
  using namespace kinetic::signal;
  const Fixture fixture = makeFixture();
  SignalQuarantineOfflineReplaySession session{};
  const auto config =
      makeSignalQuarantineOfflineReplaySessionConfig(3U, 100U, 55U, 2U);
  assert(session.activateQuiescent(config).accepted());
  assert(session
             .execute(fixture.policy, fixture.input.candidate,
                      fixture.input.authorization, fixture.input.permit)
             .status == SignalQuarantineOfflineReplaySessionStatus::Executed);
  assert(session.seal().status ==
         SignalQuarantineOfflineReplaySessionStatus::Sealed);
  return session;
}

void putU32(std::byte *output, const std::uint32_t value) noexcept {
  for (std::size_t index = 0U; index < 4U; ++index) {
    output[index] = static_cast<std::byte>((value >> (index * 8U)) & 0xFFU);
  }
}

void putU64(std::byte *output, const std::uint64_t value) noexcept {
  for (std::size_t index = 0U; index < 8U; ++index) {
    output[index] = static_cast<std::byte>((value >> (index * 8U)) & 0xFFU);
  }
}

std::uint64_t checksum(const std::span<const std::byte> bytes) noexcept {
  std::uint64_t hash = 14'695'981'039'346'656'037ULL;
  const auto add = [&hash](const std::span<const std::byte> part) noexcept {
    for (const std::byte byte : part) {
      hash ^= std::to_integer<std::uint8_t>(byte);
      hash *= 1'099'511'628'211ULL;
    }
  };
  add(bytes.first(104U));
  add(bytes.subspan(
      kinetic::signal::kSignalQuarantineOfflineTranscriptHeaderBytes));
  return hash;
}

} // namespace

int main() {
  using namespace kinetic::signal;
  SignalQuarantineOfflineReplaySession active{};
  assert(active
             .activateQuiescent(
                 makeSignalQuarantineOfflineReplaySessionConfig(1U, 1U, 1U, 1U))
             .accepted());
  SignalQuarantineOfflineTranscriptFrame rejected_frame{};
  assert(
      encodeSignalQuarantineOfflineTranscript(active, rejected_frame).status ==
      SignalQuarantineOfflineTranscriptCodecStatus::SessionRejected);

  const SignalQuarantineOfflineReplaySession session = makeSession();
  SignalQuarantineOfflineTranscriptFrame frame{};
  const auto encoded = encodeSignalQuarantineOfflineTranscript(session, frame);
  assert(encoded.valid());
  assert(encoded.entries == 1U);
  assert(encoded.bytes == kSignalQuarantineOfflineTranscriptHeaderBytes +
                              kSignalQuarantineOfflineTranscriptEntryBytes);
  assert(encoded.wire_checksum != 0U);

  SignalQuarantineOfflineTranscriptArtifact artifact{};
  const auto decoded = decodeSignalQuarantineOfflineTranscript(
      std::span<const std::byte>(frame.data(), encoded.bytes), artifact);
  assert(decoded.valid());
  assert(validateSignalQuarantineOfflineTranscriptArtifact(artifact));
  assert(artifact.entry_count == session.size());
  assert(artifact.maximum_entries == session.config().maximum_entries);
  assert(artifact.session_config_checksum == session.config().checksum);
  assert(artifact.summary.checksum == session.summary().checksum);
  assert(artifact.entries[0U].chain_checksum ==
         session.entry(0U)->chain_checksum);

  SignalQuarantineOfflineTranscriptArtifact unchanged = artifact;
  SignalQuarantineOfflineTranscriptFrame damaged = frame;
  damaged[0U] ^= std::byte{1U};
  assert(
      decodeSignalQuarantineOfflineTranscript(
          std::span<const std::byte>(damaged.data(), encoded.bytes), unchanged)
          .status ==
      SignalQuarantineOfflineTranscriptCodecStatus::InvalidMagic);
  assert(unchanged.summary.checksum == artifact.summary.checksum);
  damaged = frame;
  damaged[kSignalQuarantineOfflineTranscriptHeaderBytes + 1U] ^= std::byte{1U};
  assert(
      decodeSignalQuarantineOfflineTranscript(
          std::span<const std::byte>(damaged.data(), encoded.bytes), unchanged)
          .status ==
      SignalQuarantineOfflineTranscriptCodecStatus::ChecksumMismatch);
  assert(decodeSignalQuarantineOfflineTranscript(
             std::span<const std::byte>(frame.data(), encoded.bytes - 1U),
             unchanged)
             .status ==
         SignalQuarantineOfflineTranscriptCodecStatus::SizeMismatch);

  damaged = frame;
  putU32(damaged.data() + 40U, 0U);
  putU64(damaged.data() + 104U, 0U);
  putU64(damaged.data() + 104U,
         checksum(std::span<const std::byte>(damaged.data(), encoded.bytes)));
  assert(
      decodeSignalQuarantineOfflineTranscript(
          std::span<const std::byte>(damaged.data(), encoded.bytes), unchanged)
          .status ==
      SignalQuarantineOfflineTranscriptCodecStatus::ArtifactRejected);

  SignalQuarantineOfflineTranscriptFrame repeated{};
  const auto repeated_result =
      encodeSignalQuarantineOfflineTranscript(session, repeated);
  assert(repeated_result.valid());
  assert(repeated_result.bytes == encoded.bytes);
  assert(repeated_result.wire_checksum == encoded.wire_checksum);
  assert(std::equal(frame.begin(), frame.begin() + encoded.bytes,
                    repeated.begin()));
  return 0;
}
