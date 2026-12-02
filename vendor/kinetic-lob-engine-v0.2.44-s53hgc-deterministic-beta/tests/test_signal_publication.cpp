#include "kinetic/signal/SignalPublication.h"

#include <cassert>
#include <limits>

namespace {

kinetic::signal::SignalPublicationInput
input(const std::uint64_t sequence, const std::uint64_t timestamp) noexcept {
  kinetic::signal::SignalPublicationInput value{};
  value.signal.status = kinetic::signal::PressureSignalStatus::Applied;
  value.signal.previous_regime = kinetic::signal::PressureRegime::Neutral;
  value.signal.regime = kinetic::signal::PressureRegime::BidDominant;
  value.signal.score = 0.5;
  value.signal.confidence = 1.0;
  value.signal.plan_generation = 20U;
  value.signal.pressure_generation = 10U;
  value.signal.kinetic_sequence = sequence;
  value.pressure.status =
      kinetic::features::MultiHorizonPressureStatus::Applied;
  value.pressure.pressure = 0.3;
  value.pressure.raw_pressure = 0.4;
  value.pressure.plan_generation = 10U;
  value.pressure.ofi_generation = 1U;
  value.pressure.clipped = true;
  value.qualified_signal_generation = 20U;
  value.qualified_pressure_generation = 10U;
  value.qualified_ofi_generation = 1U;
  value.evaluation_timestamp_ns = timestamp;
  value.publishable_ready = true;
  return value;
}

} // namespace

int main() {
  using kinetic::signal::SignalPublicationStatus;
  using kinetic::signal::SignalPublisher;

  SignalPublisher publisher{};
  auto not_ready = input(1U, 1'000U);
  not_ready.publishable_ready = false;
  assert(publisher.publish(not_ready).status ==
         SignalPublicationStatus::NotReady);

  const auto first = publisher.publish(input(1U, 1'000U));
  assert(first.published());
  assert(first.record.publication_sequence == 1U);
  assert(first.record.kinetic_sequence == 1U);
  assert(first.record.output_epoch == 1U);
  assert((first.record.flags &
          kinetic::signal::kPublishedSignalFlagPressureClipped) != 0U);
  assert((first.record.flags &
          kinetic::signal::kPublishedSignalFlagRegimeChanged) != 0U);
  assert(SignalPublisher::verify(first.record));
  auto corrupted = first.record;
  corrupted.score += 0.1F;
  assert(!SignalPublisher::verify(corrupted));

  assert(publisher.preflight(2U, 1'001U) == SignalPublicationStatus::Published);
  assert(publisher.preflight(1U, 1'001U) ==
         SignalPublicationStatus::SequenceRegression);
  assert(publisher.preflight(2U, 999U) ==
         SignalPublicationStatus::TimeRegression);

  assert(publisher.publish(input(1U, 1'001U)).status ==
         SignalPublicationStatus::SequenceRegression);
  assert(publisher.publish(input(2U, 999U)).status ==
         SignalPublicationStatus::TimeRegression);

  auto mismatch = input(2U, 1'001U);
  mismatch.qualified_pressure_generation = 11U;
  assert(publisher.publish(mismatch).status ==
         SignalPublicationStatus::GenerationMismatch);
  auto invalid = input(2U, 1'001U);
  invalid.signal.status =
      kinetic::signal::PressureSignalStatus::InvalidProjection;
  assert(publisher.publish(invalid).status ==
         SignalPublicationStatus::InvalidInput);
  auto non_finite = input(2U, 1'001U);
  non_finite.signal.score = std::numeric_limits<double>::infinity();
  assert(publisher.publish(non_finite).status ==
         SignalPublicationStatus::NonFiniteValue);

  const auto second = publisher.publish(input(2U, 1'001U));
  assert(second.published());
  assert(second.record.publication_sequence == 2U);
  assert(publisher.publicationSequence() == 2U);
  assert(publisher.lastKineticSequence() == 2U);
  assert(publisher.lastTimestampNs() == 1'001U);
  assert(publisher.outputEpoch() == 1U);
  assert(publisher.canAdvanceOutputEpoch());
  assert(publisher.advanceOutputEpochQuiescent());
  assert(publisher.outputEpoch() == 2U);
  publisher.reset();
  assert(publisher.publicationSequence() == 0U);
  assert(publisher.lastKineticSequence() == 0U);
  assert(publisher.outputEpoch() == 1U);
  return 0;
}
