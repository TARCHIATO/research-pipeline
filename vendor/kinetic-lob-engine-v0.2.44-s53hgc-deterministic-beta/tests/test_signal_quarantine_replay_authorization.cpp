#include "kinetic/signal/SignalQuarantineReplayAuthorization.h"

#include <cassert>

namespace {

kinetic::signal::SignalQuarantineReplayCandidate makeCandidate() noexcept {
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
  return selected.candidate;
}

} // namespace

int main() {
  using namespace kinetic::signal;

  const SignalQuarantineReplayCandidate candidate = makeCandidate();
  const SignalQuarantineReplayPolicy policy =
      makeSignalQuarantineReplayPolicy(1U, 42U, 100U);
  assert(validateSignalQuarantineReplayPolicy(policy));
  SignalQuarantineReplayPolicy changed_policy = policy;
  ++changed_policy.maximum_ttl_ns;
  assert(!validateSignalQuarantineReplayPolicy(changed_policy));

  SignalQuarantineReplayAuthorizationGate gate{};
  assert(gate.issue(candidate, 1U, 55U, 100U, 200U).status ==
         SignalQuarantineReplayAuthorizationStatus::NotConfigured);
  changed_policy = policy;
  ++changed_policy.checksum;
  assert(gate.activatePolicyQuiescent(changed_policy).status ==
         SignalQuarantineReplayAuthorizationStatus::InvalidPolicy);
  assert(gate.activatePolicyQuiescent(policy).status ==
         SignalQuarantineReplayAuthorizationStatus::PolicyActivated);
  assert(gate.state() == SignalQuarantineReplayAuthorizationState::Ready);
  assert(gate.activatePolicyQuiescent(policy).status ==
         SignalQuarantineReplayAuthorizationStatus::PolicyGenerationRejected);

  SignalQuarantineReplayCandidate invalid_candidate = candidate;
  ++invalid_candidate.checksum;
  assert(gate.issue(invalid_candidate, 1U, 55U, 100U, 200U).status ==
         SignalQuarantineReplayAuthorizationStatus::InvalidCandidate);
  assert(gate.issue(candidate, 1U, 55U, 100U, 201U).status ==
         SignalQuarantineReplayAuthorizationStatus::InvalidRequest);
  assert(gate.issue(candidate, 0U, 55U, 100U, 200U).status ==
         SignalQuarantineReplayAuthorizationStatus::InvalidRequest);

  const SignalQuarantineReplayAuthorizationResult issued =
      gate.issue(candidate, 1U, 55U, 100U, 200U);
  assert(issued.status ==
         SignalQuarantineReplayAuthorizationStatus::AuthorizationIssued);
  assert(gate.state() == SignalQuarantineReplayAuthorizationState::Issued);
  assert(validateSignalQuarantineReplayAuthorization(policy, candidate,
                                                     issued.authorization));
  assert(issued.authorization.authorization_sequence == 1U);
  assert(issued.authorization.command_id == 1U);
  assert(issued.authorization.target_run_id == 55U);
  assert(gate.issue(candidate, 2U, 56U, 101U, 200U).status ==
         SignalQuarantineReplayAuthorizationStatus::AuthorizationPending);
  const SignalQuarantineReplayPolicy second_policy =
      makeSignalQuarantineReplayPolicy(2U, 43U, 200U);
  assert(gate.activatePolicyQuiescent(second_policy).status ==
         SignalQuarantineReplayAuthorizationStatus::AuthorizationPending);

  SignalQuarantineReplayAuthorization changed_authorization =
      issued.authorization;
  ++changed_authorization.target_run_id;
  assert(gate.claim(candidate, changed_authorization, 150U).status ==
         SignalQuarantineReplayAuthorizationStatus::AuthorizationMismatch);
  assert(gate.claim(candidate, issued.authorization, 99U).status ==
         SignalQuarantineReplayAuthorizationStatus::NotYetValid);
  const SignalQuarantineReplayAuthorizationResult claimed =
      gate.claim(candidate, issued.authorization, 150U);
  assert(claimed.status ==
         SignalQuarantineReplayAuthorizationStatus::PermitClaimed);
  assert(gate.state() == SignalQuarantineReplayAuthorizationState::Claimed);
  assert(validateSignalQuarantineReplayPermit(issued.authorization, candidate,
                                              claimed.permit));
  assert(claimed.permit.frame == candidate.frame);
  SignalQuarantineReplayPermit changed_permit = claimed.permit;
  changed_permit.frame.back() ^= std::byte{1U};
  changed_permit.checksum =
      signalQuarantineReplayPermitChecksum(changed_permit);
  assert(!validateSignalQuarantineReplayPermit(issued.authorization, candidate,
                                               changed_permit));
  assert(gate.claim(candidate, issued.authorization, 151U).status ==
         SignalQuarantineReplayAuthorizationStatus::NoAuthorizationPending);
  assert(gate.issue(candidate, 1U, 56U, 300U, 400U).status ==
         SignalQuarantineReplayAuthorizationStatus::CommandIdRejected);

  const SignalQuarantineReplayAuthorizationResult expires =
      gate.issue(candidate, 2U, 56U, 300U, 400U);
  assert(expires.status ==
         SignalQuarantineReplayAuthorizationStatus::AuthorizationIssued);
  assert(gate.claim(candidate, expires.authorization, 401U).status ==
         SignalQuarantineReplayAuthorizationStatus::Expired);
  assert(gate.state() == SignalQuarantineReplayAuthorizationState::Claimed);
  assert(gate.activatePolicyQuiescent(second_policy).status ==
         SignalQuarantineReplayAuthorizationStatus::PolicyActivated);
  assert(gate.policy().generation == 2U);
  assert(gate.counters().authorizations_issued == 2U);
  assert(gate.counters().permits_claimed == 1U);
  assert(gate.counters().expirations == 1U);
  return 0;
}
