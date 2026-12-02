#include "kinetic/signal/SignalQuarantineOfflineReplay.h"

#include <cassert>

namespace {

struct Fixture final {
  kinetic::signal::SignalQuarantineReplayPolicy policy{};
  kinetic::signal::SignalQuarantineReplayCandidate candidate{};
  kinetic::signal::SignalQuarantineReplayAuthorization authorization{};
  kinetic::signal::SignalQuarantineReplayPermit permit{};
};

Fixture makeFixture() noexcept {
  using namespace kinetic::signal;
  SignalPublicationInput input{};
  input.signal.status = PressureSignalStatus::Applied;
  input.signal.regime = PressureRegime::BidDominant;
  input.signal.score = 0.25;
  input.signal.confidence = 0.75;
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
  SignalQuarantineReplayCandidateSelector selector{};
  const SignalQuarantineReplaySelectionResult selected =
      selector.select(audited.summary, 9U, 0U, record);
  assert(selected.selected());

  Fixture fixture{};
  fixture.policy = makeSignalQuarantineReplayPolicy(1U, 42U, 100U);
  fixture.candidate = selected.candidate;
  SignalQuarantineReplayAuthorizationGate gate{};
  assert(gate.activatePolicyQuiescent(fixture.policy).accepted());
  const SignalQuarantineReplayAuthorizationResult issued =
      gate.issue(fixture.candidate, 1U, 55U, 100U, 200U);
  assert(issued.status ==
         SignalQuarantineReplayAuthorizationStatus::AuthorizationIssued);
  const SignalQuarantineReplayAuthorizationResult claimed =
      gate.claim(fixture.candidate, issued.authorization, 150U);
  assert(claimed.status ==
         SignalQuarantineReplayAuthorizationStatus::PermitClaimed);
  fixture.authorization = claimed.authorization;
  fixture.permit = claimed.permit;
  return fixture;
}

} // namespace

int main() {
  using namespace kinetic::signal;
  const Fixture fixture = makeFixture();

  const SignalQuarantineOfflineReplayResult first =
      runSignalQuarantineOfflineReplay(55U, fixture.policy, fixture.candidate,
                                       fixture.authorization, fixture.permit);
  assert(first.completed());
  assert(first.codec_status == SignalWireCodecStatus::Valid);
  assert(validateSignalQuarantineOfflineReplayOutcome(first.outcome));
  assert(first.outcome.target_run_id == 55U);
  assert(first.outcome.archive_id == 1U);
  assert(first.outcome.source_output_epoch == 1U);
  assert(first.outcome.failed_output_epoch == 2U);
  assert(first.outcome.recovery_output_epoch == 3U);
  assert(first.outcome.publication_sequence == 1U);
  assert(first.outcome.kinetic_sequence == 3U);

  const SignalQuarantineOfflineReplayResult repeated =
      runSignalQuarantineOfflineReplay(55U, fixture.policy, fixture.candidate,
                                       fixture.authorization, fixture.permit);
  assert(repeated.completed());
  assert(repeated.outcome.checksum == first.outcome.checksum);

  SignalQuarantineReplayPolicy bad_policy = fixture.policy;
  ++bad_policy.checksum;
  assert(runSignalQuarantineOfflineReplay(55U, bad_policy, fixture.candidate,
                                          fixture.authorization, fixture.permit)
             .status == SignalQuarantineOfflineReplayStatus::InvalidPolicy);
  SignalQuarantineReplayCandidate bad_candidate = fixture.candidate;
  ++bad_candidate.checksum;
  assert(runSignalQuarantineOfflineReplay(55U, fixture.policy, bad_candidate,
                                          fixture.authorization, fixture.permit)
             .status == SignalQuarantineOfflineReplayStatus::InvalidCandidate);
  SignalQuarantineReplayAuthorization bad_authorization = fixture.authorization;
  ++bad_authorization.checksum;
  assert(
      runSignalQuarantineOfflineReplay(55U, fixture.policy, fixture.candidate,
                                       bad_authorization, fixture.permit)
          .status == SignalQuarantineOfflineReplayStatus::InvalidAuthorization);
  SignalQuarantineReplayPermit bad_permit = fixture.permit;
  ++bad_permit.checksum;
  assert(runSignalQuarantineOfflineReplay(55U, fixture.policy,
                                          fixture.candidate,
                                          fixture.authorization, bad_permit)
             .status == SignalQuarantineOfflineReplayStatus::InvalidPermit);
  assert(
      runSignalQuarantineOfflineReplay(56U, fixture.policy, fixture.candidate,
                                       fixture.authorization, fixture.permit)
          .status == SignalQuarantineOfflineReplayStatus::RunIdentityMismatch);

  SignalQuarantineOfflineReplayOutcome changed = first.outcome;
  ++changed.score_bits;
  assert(!validateSignalQuarantineOfflineReplayOutcome(changed));
  changed = first.outcome;
  ++changed.archive_id;
  changed.checksum = signalQuarantineOfflineReplayOutcomeChecksum(changed);
  assert(!validateSignalQuarantineOfflineReplayOutcome(changed));
  return 0;
}
