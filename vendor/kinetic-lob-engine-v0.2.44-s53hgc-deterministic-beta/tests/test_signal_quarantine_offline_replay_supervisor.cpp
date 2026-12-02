#include "kinetic/signal/SignalQuarantineOfflineReplaySupervisor.h"

#include <cassert>

namespace {

struct Fixture final {
  kinetic::signal::SignalQuarantineReplayPolicy policy{};
  kinetic::signal::SignalQuarantineOfflineReplaySessionConfig session_config{};
  kinetic::signal::SignalQuarantineArchiveAuditSummary audit{};
  kinetic::signal::SignalQuarantineArchiveRecord record{};
};

Fixture makeFixture() noexcept {
  using namespace kinetic::signal;
  SignalPublicationInput input{};
  input.signal.status = PressureSignalStatus::Applied;
  input.signal.regime = PressureRegime::BidDominant;
  input.signal.score = 0.4;
  input.signal.confidence = 0.8;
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
  const SignalQuarantineArchiveRequest request =
      makeSignalQuarantineArchiveRequest(1U, 7U, 17U, 1U, 2U, frame);
  SignalQuarantineArchiveRecordBuffer encoded{};
  assert(
      encodeSignalQuarantineArchiveRecord(request, frame, 1U, encoded).valid());

  Fixture fixture{};
  assert(decodeSignalQuarantineArchiveRecord(encoded, fixture.record).valid());
  SignalQuarantineArchiveAudit audit{};
  assert(audit.begin(9U, 1U, 0U).accepted());
  assert(audit.observe(9U, 0U, fixture.record).accepted());
  const SignalQuarantineArchiveAuditResult audited = audit.finish(9U);
  assert(audited.status == SignalQuarantineArchiveAuditStatus::Complete);
  fixture.audit = audited.summary;
  fixture.policy = makeSignalQuarantineReplayPolicy(2U, 20U, 100U);
  fixture.session_config =
      makeSignalQuarantineOfflineReplaySessionConfig(3U, 30U, 40U, 1U);
  return fixture;
}

} // namespace

int main() {
  using namespace kinetic::signal;
  const Fixture fixture = makeFixture();
  SignalQuarantineOfflineReplaySupervisor supervisor{};
  const SignalQuarantineOfflineReplayCommand execute =
      makeSignalQuarantineOfflineReplayExecuteCommand(
          2U, 50U, fixture.policy, fixture.session_config,
          fixture.audit.scanner_generation, fixture.audit.certificate_checksum,
          0U, 100U, 150U, 200U);
  assert(
      supervisor.executeCertifiedRecord(execute, fixture.audit, fixture.record)
          .status == SignalQuarantineOfflineReplaySupervisorStatus::NotActive);

  SignalQuarantineOfflineReplayCommand activate =
      makeSignalQuarantineOfflineReplayActivateCommand(1U, 50U, fixture.policy,
                                                       fixture.session_config);
  SignalQuarantineOfflineReplayCommand invalid = activate;
  ++invalid.checksum;
  assert(supervisor.activate(invalid, fixture.policy, fixture.session_config)
             .status ==
         SignalQuarantineOfflineReplaySupervisorStatus::InvalidCommand);
  const SignalQuarantineOfflineReplaySupervisorResult activated =
      supervisor.activate(activate, fixture.policy, fixture.session_config);
  assert(activated.status ==
         SignalQuarantineOfflineReplaySupervisorStatus::Activated);
  assert(supervisor.state() ==
         SignalQuarantineOfflineReplaySupervisorState::Active);
  assert(supervisor.supervisorGeneration() == 50U);
  assert(supervisor.lastCommandSequence() == 1U);

  const SignalQuarantineOfflineReplayCommand seal =
      makeSignalQuarantineOfflineReplaySealCommand(3U, 50U, fixture.policy,
                                                   fixture.session_config);
  assert(supervisor.seal(seal).status ==
         SignalQuarantineOfflineReplaySupervisorStatus::SessionRejected);
  assert(supervisor.lastCommandSequence() == 1U);

  SignalQuarantineArchiveAuditSummary invalid_audit = fixture.audit;
  ++invalid_audit.certificate_checksum;
  assert(
      supervisor.executeCertifiedRecord(execute, invalid_audit, fixture.record)
          .status ==
      SignalQuarantineOfflineReplaySupervisorStatus::InvalidAuditSummary);
  const SignalQuarantineOfflineReplayCommand wrong_audit =
      makeSignalQuarantineOfflineReplayExecuteCommand(
          2U, 50U, fixture.policy, fixture.session_config,
          fixture.audit.scanner_generation,
          fixture.audit.certificate_checksum + 1U, 0U, 100U, 150U, 200U);
  assert(supervisor
             .executeCertifiedRecord(wrong_audit, fixture.audit, fixture.record)
             .status ==
         SignalQuarantineOfflineReplaySupervisorStatus::AuditBindingMismatch);
  const SignalQuarantineOfflineReplayCommand excessive_ttl =
      makeSignalQuarantineOfflineReplayExecuteCommand(
          2U, 50U, fixture.policy, fixture.session_config,
          fixture.audit.scanner_generation, fixture.audit.certificate_checksum,
          0U, 100U, 150U, 201U);
  assert(
      supervisor
          .executeCertifiedRecord(excessive_ttl, fixture.audit, fixture.record)
          .status == SignalQuarantineOfflineReplaySupervisorStatus::
                         AuthorizationWindowRejected);

  const SignalQuarantineOfflineReplaySupervisorResult executed =
      supervisor.executeCertifiedRecord(execute, fixture.audit, fixture.record);
  assert(executed.status ==
         SignalQuarantineOfflineReplaySupervisorStatus::Executed);
  assert(executed.selection_status ==
         SignalQuarantineReplaySelectionStatus::Selected);
  assert(executed.authorization_status ==
         SignalQuarantineReplayAuthorizationStatus::PermitClaimed);
  assert(executed.session_status ==
         SignalQuarantineOfflineReplaySessionStatus::Executed);
  assert(validateSignalQuarantineOfflineReplayOutcome(executed.outcome));
  assert(supervisor.lastCommandSequence() == 2U);
  assert(
      supervisor.executeCertifiedRecord(execute, fixture.audit, fixture.record)
          .status ==
      SignalQuarantineOfflineReplaySupervisorStatus::CommandSequenceRejected);

  SignalQuarantineOfflineReplaySessionConfig wrong_config =
      fixture.session_config;
  ++wrong_config.target_run_id;
  wrong_config.checksum =
      signalQuarantineOfflineReplaySessionConfigChecksum(wrong_config);
  const SignalQuarantineOfflineReplayCommand wrong_seal =
      makeSignalQuarantineOfflineReplaySealCommand(3U, 50U, fixture.policy,
                                                   wrong_config);
  assert(supervisor.seal(wrong_seal).status ==
         SignalQuarantineOfflineReplaySupervisorStatus::IdentityMismatch);
  const SignalQuarantineOfflineReplaySupervisorResult sealed =
      supervisor.seal(seal);
  assert(sealed.status ==
         SignalQuarantineOfflineReplaySupervisorStatus::Sealed);
  assert(
      validateSignalQuarantineOfflineReplayTranscriptSummary(sealed.summary));
  assert(supervisor.state() ==
         SignalQuarantineOfflineReplaySupervisorState::Sealed);
  assert(
      supervisor.executeCertifiedRecord(execute, fixture.audit, fixture.record)
          .status == SignalQuarantineOfflineReplaySupervisorStatus::NotActive);

  const SignalQuarantineReplayPolicy next_policy =
      makeSignalQuarantineReplayPolicy(3U, 21U, 200U);
  const SignalQuarantineOfflineReplaySessionConfig next_session =
      makeSignalQuarantineOfflineReplaySessionConfig(4U, 31U, 41U, 2U);
  const SignalQuarantineOfflineReplayCommand stale_supervisor =
      makeSignalQuarantineOfflineReplayActivateCommand(4U, 50U, next_policy,
                                                       next_session);
  assert(
      supervisor.activate(stale_supervisor, next_policy, next_session).status ==
      SignalQuarantineOfflineReplaySupervisorStatus::
          SupervisorGenerationRejected);
  const SignalQuarantineOfflineReplayCommand stale_policy =
      makeSignalQuarantineOfflineReplayActivateCommand(4U, 51U, fixture.policy,
                                                       next_session);
  assert(
      supervisor.activate(stale_policy, fixture.policy, next_session).status ==
      SignalQuarantineOfflineReplaySupervisorStatus::PolicyGenerationRejected);
  const SignalQuarantineOfflineReplayCommand reactivate =
      makeSignalQuarantineOfflineReplayActivateCommand(4U, 51U, next_policy,
                                                       next_session);
  assert(supervisor.activate(reactivate, next_policy, next_session).status ==
         SignalQuarantineOfflineReplaySupervisorStatus::Activated);
  assert(supervisor.state() ==
         SignalQuarantineOfflineReplaySupervisorState::Active);
  assert(supervisor.lastCommandSequence() == 4U);
  assert(supervisor.counters().activations == 2U);
  assert(supervisor.counters().executions == 1U);
  assert(supervisor.counters().seals == 1U);
  assert(supervisor.counters().internal_faults == 0U);
  return 0;
}
