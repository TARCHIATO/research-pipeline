#include "kinetic/signal/SignalQuarantineOfflineReplaySession.h"

#include <array>
#include <cassert>

namespace {

struct ReplayInput final {
  kinetic::signal::SignalQuarantineReplayCandidate candidate{};
  kinetic::signal::SignalQuarantineReplayAuthorization authorization{};
  kinetic::signal::SignalQuarantineReplayPermit permit{};
};

struct Fixture final {
  kinetic::signal::SignalQuarantineReplayPolicy policy{};
  std::array<ReplayInput, 3U> inputs{};
};

Fixture makeFixture() noexcept {
  using namespace kinetic::signal;
  SignalPublicationInput input{};
  input.signal.status = PressureSignalStatus::Applied;
  input.signal.regime = PressureRegime::AskDominant;
  input.signal.score = -0.25;
  input.signal.confidence = 0.75;
  input.signal.plan_generation = 30U;
  input.signal.pressure_generation = 20U;
  input.signal.kinetic_sequence = 3U;
  input.pressure.status =
      kinetic::features::MultiHorizonPressureStatus::Applied;
  input.pressure.pressure = -0.25;
  input.pressure.raw_pressure = -0.5;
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
  SignalQuarantineReplayAuthorizationGate gate{};
  assert(gate.activatePolicyQuiescent(fixture.policy).accepted());
  for (std::size_t index = 0U; index < fixture.inputs.size(); ++index) {
    const SignalQuarantineReplaySelectionResult selected =
        selector.select(audited.summary, 9U, 0U, record);
    assert(selected.selected());
    const std::uint64_t command_id = index + 1U;
    const SignalQuarantineReplayAuthorizationResult issued = gate.issue(
        selected.candidate, command_id, 55U, 100U + command_id, 200U);
    assert(issued.status ==
           SignalQuarantineReplayAuthorizationStatus::AuthorizationIssued);
    const SignalQuarantineReplayAuthorizationResult claimed =
        gate.claim(selected.candidate, issued.authorization, 150U + command_id);
    assert(claimed.status ==
           SignalQuarantineReplayAuthorizationStatus::PermitClaimed);
    fixture.inputs[index] = {selected.candidate, claimed.authorization,
                             claimed.permit};
  }
  return fixture;
}

} // namespace

int main() {
  using namespace kinetic::signal;
  const Fixture fixture = makeFixture();
  SignalQuarantineOfflineReplaySession session{};

  SignalQuarantineOfflineReplaySessionConfig invalid_config =
      makeSignalQuarantineOfflineReplaySessionConfig(1U, 10U, 55U, 0U);
  assert(!validateSignalQuarantineOfflineReplaySessionConfig(invalid_config));
  assert(session.activateQuiescent(invalid_config).status ==
         SignalQuarantineOfflineReplaySessionStatus::InvalidConfig);
  const SignalQuarantineOfflineReplaySessionConfig config =
      makeSignalQuarantineOfflineReplaySessionConfig(1U, 10U, 55U, 2U);
  assert(validateSignalQuarantineOfflineReplaySessionConfig(config));
  assert(session.activateQuiescent(config).status ==
         SignalQuarantineOfflineReplaySessionStatus::Activated);
  assert(session.state() == SignalQuarantineOfflineReplaySessionState::Active);
  assert(session.seal().status ==
         SignalQuarantineOfflineReplaySessionStatus::EmptyTranscript);
  assert(session.activateQuiescent(config).status ==
         SignalQuarantineOfflineReplaySessionStatus::SessionActive);

  const ReplayInput &first = fixture.inputs[0U];
  const SignalQuarantineOfflineReplaySessionResult first_result =
      session.execute(fixture.policy, first.candidate, first.authorization,
                      first.permit);
  assert(first_result.status ==
         SignalQuarantineOfflineReplaySessionStatus::Executed);
  assert(first_result.replay_status ==
         SignalQuarantineOfflineReplayStatus::Completed);
  assert(validateSignalQuarantineOfflineReplayOutcome(first_result.outcome));
  assert(
      validateSignalQuarantineOfflineReplayTranscriptEntry(first_result.entry));
  assert(first_result.entry.execution_sequence == 1U);
  assert(first_result.entry.prior_chain_checksum == config.checksum);
  assert(session.size() == 1U);

  assert(session
             .execute(fixture.policy, first.candidate, first.authorization,
                      first.permit)
             .status ==
         SignalQuarantineOfflineReplaySessionStatus::AuthorizationRegression);

  const ReplayInput &second = fixture.inputs[1U];
  SignalQuarantineReplayAuthorization command_regression = second.authorization;
  command_regression.command_id = first.authorization.command_id;
  command_regression.checksum =
      signalQuarantineReplayAuthorizationChecksum(command_regression);
  SignalQuarantineReplayPermit command_permit = second.permit;
  command_permit.command_id = command_regression.command_id;
  command_permit.authorization_checksum = command_regression.checksum;
  command_permit.checksum =
      signalQuarantineReplayPermitChecksum(command_permit);
  assert(session
             .execute(fixture.policy, second.candidate, command_regression,
                      command_permit)
             .status ==
         SignalQuarantineOfflineReplaySessionStatus::CommandRegression);

  SignalQuarantineReplayCandidate candidate_regression = second.candidate;
  candidate_regression.candidate_sequence = first.candidate.candidate_sequence;
  candidate_regression.checksum =
      signalQuarantineReplayCandidateChecksum(candidate_regression);
  SignalQuarantineReplayAuthorization candidate_authorization =
      second.authorization;
  candidate_authorization.candidate_sequence =
      candidate_regression.candidate_sequence;
  candidate_authorization.candidate_checksum = candidate_regression.checksum;
  candidate_authorization.checksum =
      signalQuarantineReplayAuthorizationChecksum(candidate_authorization);
  SignalQuarantineReplayPermit candidate_permit = second.permit;
  candidate_permit.authorization_checksum = candidate_authorization.checksum;
  candidate_permit.candidate_checksum = candidate_regression.checksum;
  candidate_permit.checksum =
      signalQuarantineReplayPermitChecksum(candidate_permit);
  assert(session
             .execute(fixture.policy, candidate_regression,
                      candidate_authorization, candidate_permit)
             .status ==
         SignalQuarantineOfflineReplaySessionStatus::CandidateRegression);

  SignalQuarantineReplayPermit invalid_permit = second.permit;
  ++invalid_permit.checksum;
  const SignalQuarantineOfflineReplaySessionResult rejected = session.execute(
      fixture.policy, second.candidate, second.authorization, invalid_permit);
  assert(rejected.status ==
         SignalQuarantineOfflineReplaySessionStatus::ReplayRejected);
  assert(rejected.replay_status ==
         SignalQuarantineOfflineReplayStatus::InvalidPermit);
  assert(session.size() == 1U);

  const SignalQuarantineOfflineReplaySessionResult second_result =
      session.execute(fixture.policy, second.candidate, second.authorization,
                      second.permit);
  assert(second_result.status ==
         SignalQuarantineOfflineReplaySessionStatus::Executed);
  assert(second_result.entry.execution_sequence == 2U);
  assert(second_result.entry.prior_chain_checksum ==
         first_result.entry.chain_checksum);
  assert(session.entry(0U) != nullptr);
  assert(session.entry(1U) != nullptr);
  assert(session.entry(2U) == nullptr);

  const ReplayInput &third = fixture.inputs[2U];
  assert(session
             .execute(fixture.policy, third.candidate, third.authorization,
                      third.permit)
             .status ==
         SignalQuarantineOfflineReplaySessionStatus::TranscriptFull);

  const SignalQuarantineOfflineReplaySessionResult sealed = session.seal();
  assert(sealed.status == SignalQuarantineOfflineReplaySessionStatus::Sealed);
  assert(session.state() == SignalQuarantineOfflineReplaySessionState::Sealed);
  assert(
      validateSignalQuarantineOfflineReplayTranscriptSummary(sealed.summary));
  assert(sealed.summary.accepted_entries == 2U);
  assert(sealed.summary.rolling_checksum == second_result.entry.chain_checksum);
  assert(session
             .execute(fixture.policy, third.candidate, third.authorization,
                      third.permit)
             .status == SignalQuarantineOfflineReplaySessionStatus::NotActive);

  assert(session.activateQuiescent(config).status ==
         SignalQuarantineOfflineReplaySessionStatus::GenerationRejected);
  const SignalQuarantineOfflineReplaySessionConfig reused_id =
      makeSignalQuarantineOfflineReplaySessionConfig(2U, 10U, 56U, 1U);
  assert(session.activateQuiescent(reused_id).status ==
         SignalQuarantineOfflineReplaySessionStatus::SessionIdRejected);
  const SignalQuarantineOfflineReplaySessionConfig next_config =
      makeSignalQuarantineOfflineReplaySessionConfig(2U, 11U, 56U, 1U);
  assert(session.activateQuiescent(next_config).status ==
         SignalQuarantineOfflineReplaySessionStatus::Activated);
  assert(session.size() == 0U);
  assert(session.summary().checksum == 0U);
  assert(session.counters().activations == 2U);
  assert(session.counters().executions == 2U);
  assert(session.counters().duplicate_or_regression_rejections == 3U);
  assert(session.counters().full_rejections == 1U);
  assert(session.counters().seals == 1U);
  return 0;
}
