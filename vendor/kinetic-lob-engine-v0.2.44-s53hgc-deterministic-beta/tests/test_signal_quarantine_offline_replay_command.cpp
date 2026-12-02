#include "kinetic/signal/SignalQuarantineOfflineReplayCommand.h"

#include <cassert>
#include <limits>

int main() {
  using namespace kinetic::signal;
  const SignalQuarantineReplayPolicy policy =
      makeSignalQuarantineReplayPolicy(2U, 20U, 100U);
  const SignalQuarantineOfflineReplaySessionConfig session_config =
      makeSignalQuarantineOfflineReplaySessionConfig(3U, 30U, 40U, 8U);

  const SignalQuarantineOfflineReplayCommand activate =
      makeSignalQuarantineOfflineReplayActivateCommand(1U, 50U, policy,
                                                       session_config);
  assert(validateSignalQuarantineOfflineReplayCommand(activate));
  assert(activate.operation ==
         SignalQuarantineOfflineReplayCommandOperation::Activate);
  assert(activate.maximum_ttl_ns == policy.maximum_ttl_ns);
  assert(activate.maximum_entries == session_config.maximum_entries);

  const SignalQuarantineOfflineReplayCommand execute =
      makeSignalQuarantineOfflineReplayExecuteCommand(
          2U, 50U, policy, session_config, 6U, 70U, 0U, 1000U, 1050U, 1100U);
  assert(validateSignalQuarantineOfflineReplayCommand(execute));
  assert(execute.operation ==
         SignalQuarantineOfflineReplayCommandOperation::ExecuteCertifiedRecord);
  assert(execute.record_index == 0U);
  assert(execute.maximum_ttl_ns == 0U);

  const SignalQuarantineOfflineReplayCommand seal =
      makeSignalQuarantineOfflineReplaySealCommand(3U, 50U, policy,
                                                   session_config);
  assert(validateSignalQuarantineOfflineReplayCommand(seal));
  assert(seal.operation == SignalQuarantineOfflineReplayCommandOperation::Seal);

  SignalQuarantineOfflineReplayCommand changed = activate;
  ++changed.checksum;
  assert(!validateSignalQuarantineOfflineReplayCommand(changed));
  changed = activate;
  changed.scanner_generation = 1U;
  changed.checksum = signalQuarantineOfflineReplayCommandChecksum(changed);
  assert(!validateSignalQuarantineOfflineReplayCommand(changed));
  changed = execute;
  changed.maximum_ttl_ns = 1U;
  changed.checksum = signalQuarantineOfflineReplayCommandChecksum(changed);
  assert(!validateSignalQuarantineOfflineReplayCommand(changed));
  changed = execute;
  changed.claim_at_ns = changed.expires_at_ns + 1U;
  changed.checksum = signalQuarantineOfflineReplayCommandChecksum(changed);
  assert(!validateSignalQuarantineOfflineReplayCommand(changed));
  changed = execute;
  changed.record_index = std::numeric_limits<std::uint64_t>::max();
  changed.checksum = signalQuarantineOfflineReplayCommandChecksum(changed);
  assert(!validateSignalQuarantineOfflineReplayCommand(changed));
  changed = seal;
  changed.issued_at_ns = 1U;
  changed.checksum = signalQuarantineOfflineReplayCommandChecksum(changed);
  assert(!validateSignalQuarantineOfflineReplayCommand(changed));
  changed = seal;
  changed.operation =
      static_cast<SignalQuarantineOfflineReplayCommandOperation>(99U);
  changed.checksum = signalQuarantineOfflineReplayCommandChecksum(changed);
  assert(!validateSignalQuarantineOfflineReplayCommand(changed));
  return 0;
}
