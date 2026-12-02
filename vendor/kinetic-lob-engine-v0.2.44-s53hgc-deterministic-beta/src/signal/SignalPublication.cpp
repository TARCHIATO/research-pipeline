#include "kinetic/signal/SignalPublication.h"

#include <bit>
#include <cmath>
#include <limits>

namespace kinetic::signal {

namespace {

void mixByte(std::uint32_t &hash, const std::uint8_t value) noexcept {
  hash ^= value;
  hash *= 16'777'619U;
}

template <typename Unsigned>
void mixUnsigned(std::uint32_t &hash, const Unsigned value) noexcept {
  static_assert(std::is_unsigned_v<Unsigned>);
  for (std::size_t index = 0U; index < sizeof(Unsigned); ++index) {
    mixByte(hash, static_cast<std::uint8_t>(
                      value >> static_cast<unsigned int>(index * 8U)));
  }
}

bool validRegime(const PressureRegime regime) noexcept {
  return regime == PressureRegime::Neutral ||
         regime == PressureRegime::BidDominant ||
         regime == PressureRegime::AskDominant;
}

} // namespace

SignalPublicationResult
SignalPublisher::publish(const SignalPublicationInput &input) noexcept {
  SignalPublicationResult result{};
  if (!input.publishable_ready) {
    result.status = SignalPublicationStatus::NotReady;
    return result;
  }
  if (!input.signal.applied() || !input.pressure.applied() ||
      input.signal.kinetic_sequence == 0U ||
      input.evaluation_timestamp_ns == 0U ||
      !validRegime(input.signal.regime)) {
    return result;
  }
  if (input.qualified_signal_generation == 0U ||
      input.qualified_pressure_generation == 0U ||
      input.qualified_ofi_generation == 0U ||
      input.signal.plan_generation != input.qualified_signal_generation ||
      input.signal.pressure_generation != input.qualified_pressure_generation ||
      input.pressure.plan_generation != input.qualified_pressure_generation ||
      input.pressure.ofi_generation != input.qualified_ofi_generation) {
    result.status = SignalPublicationStatus::GenerationMismatch;
    return result;
  }
  result.status =
      preflight(input.signal.kinetic_sequence, input.evaluation_timestamp_ns);
  if (result.status != SignalPublicationStatus::Published) {
    return result;
  }
  if (!std::isfinite(input.signal.score) ||
      !std::isfinite(input.signal.confidence) ||
      !std::isfinite(input.pressure.pressure) ||
      !std::isfinite(input.pressure.raw_pressure) ||
      input.signal.confidence < 0.0 || input.signal.confidence > 1.0) {
    result.status = SignalPublicationStatus::NonFiniteValue;
    return result;
  }
  PublishedSignalRecord record{};
  record.valid = 1U;
  record.regime = static_cast<std::uint8_t>(input.signal.regime);
  record.publication_sequence = publication_sequence_ + 1U;
  record.kinetic_sequence = input.signal.kinetic_sequence;
  record.signal_plan_generation = input.signal.plan_generation;
  record.pressure_plan_generation = input.pressure.plan_generation;
  record.ofi_plan_generation = input.pressure.ofi_generation;
  record.evaluation_timestamp_ns = input.evaluation_timestamp_ns;
  record.score = static_cast<float>(input.signal.score);
  record.confidence = static_cast<float>(input.signal.confidence);
  record.pressure = static_cast<float>(input.pressure.pressure);
  record.raw_pressure = static_cast<float>(input.pressure.raw_pressure);
  record.flags = kPublishedSignalFlagValid | kPublishedSignalFlagQualified;
  if (input.pressure.clipped) {
    record.flags |= kPublishedSignalFlagPressureClipped;
  }
  if (input.signal.previous_regime != input.signal.regime) {
    record.flags |= kPublishedSignalFlagRegimeChanged;
  }
  record.output_epoch = output_epoch_;
  record.payload_checksum = checksum(record);

  publication_sequence_ = record.publication_sequence;
  last_kinetic_sequence_ = record.kinetic_sequence;
  last_timestamp_ns_ = record.evaluation_timestamp_ns;
  has_publication_ = true;
  result.record = record;
  result.status = SignalPublicationStatus::Published;
  return result;
}

SignalPublicationStatus SignalPublisher::preflight(
    const std::uint64_t kinetic_sequence,
    const std::uint64_t evaluation_timestamp_ns) const noexcept {
  if (kinetic_sequence == 0U || evaluation_timestamp_ns == 0U) {
    return SignalPublicationStatus::InvalidInput;
  }
  if (has_publication_ && kinetic_sequence <= last_kinetic_sequence_) {
    return SignalPublicationStatus::SequenceRegression;
  }
  if (has_publication_ && evaluation_timestamp_ns < last_timestamp_ns_) {
    return SignalPublicationStatus::TimeRegression;
  }
  if (publication_sequence_ == std::numeric_limits<std::uint64_t>::max()) {
    return SignalPublicationStatus::SequenceExhausted;
  }
  return SignalPublicationStatus::Published;
}

std::uint32_t
SignalPublisher::checksum(const PublishedSignalRecord &record) noexcept {
  std::uint32_t hash = 2'166'136'261U;
  mixUnsigned(hash, record.magic);
  mixUnsigned(hash, record.schema_version);
  mixUnsigned(hash, record.valid);
  mixUnsigned(hash, record.regime);
  mixUnsigned(hash, record.publication_sequence);
  mixUnsigned(hash, record.kinetic_sequence);
  mixUnsigned(hash, record.signal_plan_generation);
  mixUnsigned(hash, record.pressure_plan_generation);
  mixUnsigned(hash, record.ofi_plan_generation);
  mixUnsigned(hash, record.evaluation_timestamp_ns);
  mixUnsigned(hash, std::bit_cast<std::uint32_t>(record.score));
  mixUnsigned(hash, std::bit_cast<std::uint32_t>(record.confidence));
  mixUnsigned(hash, std::bit_cast<std::uint32_t>(record.pressure));
  mixUnsigned(hash, std::bit_cast<std::uint32_t>(record.raw_pressure));
  mixUnsigned(hash, record.flags);
  mixUnsigned(hash, record.output_epoch);
  return hash;
}

bool SignalPublisher::verify(const PublishedSignalRecord &record) noexcept {
  return record.magic == kPublishedSignalMagic &&
         record.schema_version == kPublishedSignalSchemaVersion &&
         record.valid == 1U &&
         record.regime <=
             static_cast<std::uint8_t>(PressureRegime::AskDominant) &&
         record.publication_sequence != 0U && record.kinetic_sequence != 0U &&
         record.signal_plan_generation != 0U &&
         record.pressure_plan_generation != 0U &&
         record.ofi_plan_generation != 0U &&
         record.evaluation_timestamp_ns != 0U && record.output_epoch != 0U &&
         (record.flags & kPublishedSignalFlagValid) != 0U &&
         (record.flags & kPublishedSignalFlagQualified) != 0U &&
         std::isfinite(record.score) && std::isfinite(record.confidence) &&
         std::isfinite(record.pressure) && std::isfinite(record.raw_pressure) &&
         record.confidence >= 0.0F && record.confidence <= 1.0F &&
         record.payload_checksum == checksum(record);
}

bool SignalPublisher::canAdvanceOutputEpoch() const noexcept {
  return output_epoch_ != std::numeric_limits<std::uint64_t>::max();
}

bool SignalPublisher::advanceOutputEpochQuiescent() noexcept {
  if (!canAdvanceOutputEpoch()) {
    return false;
  }
  ++output_epoch_;
  return true;
}

void SignalPublisher::reset() noexcept {
  publication_sequence_ = 0U;
  last_kinetic_sequence_ = 0U;
  last_timestamp_ns_ = 0U;
  output_epoch_ = 1U;
  has_publication_ = false;
}

} // namespace kinetic::signal
