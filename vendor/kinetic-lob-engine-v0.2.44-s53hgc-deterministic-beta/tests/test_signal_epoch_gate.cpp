#include "kinetic/signal/SignalEpochGate.h"

#include <cassert>
#include <cstdint>

namespace {

kinetic::signal::SignalPublicationInput input(const std::uint64_t sequence,
                                              const std::uint64_t now_ns) {
  kinetic::signal::SignalPublicationInput value{};
  value.signal.status = kinetic::signal::PressureSignalStatus::Applied;
  value.signal.regime = kinetic::signal::PressureRegime::BidDominant;
  value.signal.score = 0.25;
  value.signal.confidence = 0.25;
  value.signal.plan_generation = 20U;
  value.signal.pressure_generation = 10U;
  value.signal.kinetic_sequence = sequence;
  value.pressure.status =
      kinetic::features::MultiHorizonPressureStatus::Applied;
  value.pressure.pressure = 0.25;
  value.pressure.raw_pressure = 0.25;
  value.pressure.plan_generation = 10U;
  value.pressure.ofi_generation = 1U;
  value.qualified_signal_generation = 20U;
  value.qualified_pressure_generation = 10U;
  value.qualified_ofi_generation = 1U;
  value.evaluation_timestamp_ns = now_ns;
  value.publishable_ready = true;
  return value;
}

} // namespace

int main() {
  using kinetic::signal::SignalEpochGateStatus;

  kinetic::signal::SignalPublisher publisher{};
  const auto first = publisher.publish(input(1U, 100U));
  const auto second = publisher.publish(input(2U, 200U));
  assert(first.published() && second.published());

  kinetic::signal::SignalEpochGate gate{};
  auto result = gate.observe(first.record);
  assert(result.accepted());
  assert(result.active_epoch == 1U);
  result = gate.observe(second.record);
  assert(result.accepted());
  assert(gate.acknowledgeReset(2U).status ==
         SignalEpochGateStatus::NoPendingReset);

  assert(publisher.advanceOutputEpochQuiescent());
  const auto fourth = publisher.publish(input(4U, 400U));
  assert(fourth.published());
  assert(fourth.record.publication_sequence == 3U);
  assert(fourth.record.output_epoch == 2U);
  result = gate.observe(fourth.record);
  assert(result.status == SignalEpochGateStatus::ResetRequired);
  assert(result.pending_epoch == 2U);
  assert(gate.resetPending());
  assert(gate.observe(fourth.record).status ==
         SignalEpochGateStatus::ResetPending);
  assert(gate.acknowledgeReset(3U).status ==
         SignalEpochGateStatus::ResetEpochMismatch);
  result = gate.acknowledgeReset(2U);
  assert(result.accepted());
  assert(result.record.publication_sequence == 3U);
  assert(result.active_epoch == 2U);
  assert(!gate.resetPending());

  const auto fifth = publisher.publish(input(5U, 500U));
  assert(gate.observe(fifth.record).accepted());

  auto discontinuity = publisher.publish(input(6U, 600U)).record;
  discontinuity.publication_sequence += 1U;
  discontinuity.payload_checksum =
      kinetic::signal::SignalPublisher::checksum(discontinuity);
  result = gate.observe(discontinuity);
  assert(result.status == SignalEpochGateStatus::PublicationDiscontinuity);
  assert(gate.faulted());
  assert(gate.observe(fifth.record).status == SignalEpochGateStatus::Faulted);

  assert(!gate.seedQuiescent(0U, 0U, 0U));
  assert(gate.faulted());
  assert(gate.seedQuiescent(2U, 4U, 5U));
  assert(!gate.faulted());
  assert(gate.activeEpoch() == 2U);
  const auto sixth = publisher.publish(input(7U, 700U));
  assert(sixth.record.publication_sequence == 6U);
  auto resumed = sixth.record;
  resumed.publication_sequence = 5U;
  resumed.payload_checksum =
      kinetic::signal::SignalPublisher::checksum(resumed);
  assert(gate.observe(resumed).accepted());

  const auto &counters = gate.counters();
  assert(counters.observations == 8U);
  assert(counters.accepted == 5U);
  assert(counters.reset_required == 1U);
  assert(counters.reset_pending == 1U);
  assert(counters.publication_discontinuities == 1U);
  assert(counters.reset_acknowledgements == 1U);
  assert(counters.invalid_acknowledgements == 2U);
  assert(counters.quiescent_seeds == 1U);
  assert(counters.invalid_seeds == 1U);
  assert(counters.faulted_rejections == 1U);
  return 0;
}
