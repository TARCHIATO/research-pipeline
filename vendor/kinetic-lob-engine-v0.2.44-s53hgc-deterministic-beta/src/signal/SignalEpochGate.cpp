#include "kinetic/signal/SignalEpochGate.h"

#include <limits>

namespace kinetic::signal {

SignalEpochGateResult
SignalEpochGate::observe(const PublishedSignalRecord &record) noexcept {
  saturatingIncrement(counters_.observations);
  if (faulted_) {
    saturatingIncrement(counters_.faulted_rejections);
    return currentResult(SignalEpochGateStatus::Faulted, record);
  }
  if (has_pending_) {
    saturatingIncrement(counters_.reset_pending);
    return currentResult(SignalEpochGateStatus::ResetPending, record);
  }
  if (!SignalPublisher::verify(record)) {
    return reject(record, SignalEpochGateStatus::InvalidRecord,
                  counters_.invalid_records);
  }
  if (record.output_epoch < active_epoch_) {
    return reject(record, SignalEpochGateStatus::EpochRegression,
                  counters_.epoch_regressions);
  }
  if (record.output_epoch > active_epoch_) {
    if (active_epoch_ == std::numeric_limits<std::uint64_t>::max() ||
        record.output_epoch != active_epoch_ + 1U) {
      return reject(record, SignalEpochGateStatus::EpochJump,
                    counters_.epoch_jumps);
    }
    if (has_record_ &&
        record.publication_sequence <= last_publication_sequence_) {
      return reject(record, SignalEpochGateStatus::PublicationDiscontinuity,
                    counters_.publication_discontinuities);
    }
    if (has_record_ && record.kinetic_sequence <= last_kinetic_sequence_) {
      return reject(record, SignalEpochGateStatus::KineticSequenceRegression,
                    counters_.kinetic_regressions);
    }
    pending_record_ = record;
    has_pending_ = true;
    saturatingIncrement(counters_.reset_required);
    return currentResult(SignalEpochGateStatus::ResetRequired, record);
  }

  const std::uint64_t expected_publication =
      has_record_ ? last_publication_sequence_ + 1U : 1U;
  if (record.publication_sequence != expected_publication) {
    return reject(record, SignalEpochGateStatus::PublicationDiscontinuity,
                  counters_.publication_discontinuities);
  }
  if (has_record_ && record.kinetic_sequence <= last_kinetic_sequence_) {
    return reject(record, SignalEpochGateStatus::KineticSequenceRegression,
                  counters_.kinetic_regressions);
  }
  return accept(record);
}

SignalEpochGateResult
SignalEpochGate::acknowledgeReset(const std::uint64_t output_epoch) noexcept {
  if (faulted_) {
    saturatingIncrement(counters_.faulted_rejections);
    return currentResult(SignalEpochGateStatus::Faulted);
  }
  if (!has_pending_) {
    saturatingIncrement(counters_.invalid_acknowledgements);
    return currentResult(SignalEpochGateStatus::NoPendingReset);
  }
  if (output_epoch != pending_record_.output_epoch) {
    saturatingIncrement(counters_.invalid_acknowledgements);
    return currentResult(SignalEpochGateStatus::ResetEpochMismatch,
                         pending_record_);
  }
  const PublishedSignalRecord accepted_record = pending_record_;
  has_pending_ = false;
  pending_record_ = {};
  saturatingIncrement(counters_.reset_acknowledgements);
  return accept(accepted_record);
}

bool SignalEpochGate::seedQuiescent(
    const std::uint64_t output_epoch,
    const std::uint64_t last_publication_sequence,
    const std::uint64_t last_kinetic_sequence) noexcept {
  const bool empty_seed =
      last_publication_sequence == 0U && last_kinetic_sequence == 0U;
  const bool valid_seed =
      last_publication_sequence != 0U && last_kinetic_sequence != 0U &&
      last_publication_sequence != std::numeric_limits<std::uint64_t>::max() &&
      last_kinetic_sequence != std::numeric_limits<std::uint64_t>::max();
  if (output_epoch == 0U || (!empty_seed && !valid_seed)) {
    saturatingIncrement(counters_.invalid_seeds);
    return false;
  }
  active_epoch_ = output_epoch;
  last_publication_sequence_ = last_publication_sequence;
  last_kinetic_sequence_ = last_kinetic_sequence;
  has_record_ = !empty_seed;
  has_pending_ = false;
  pending_record_ = {};
  faulted_ = false;
  saturatingIncrement(counters_.quiescent_seeds);
  return true;
}

SignalEpochGateResult
SignalEpochGate::reject(const PublishedSignalRecord &record,
                        const SignalEpochGateStatus status,
                        std::uint64_t &counter) noexcept {
  saturatingIncrement(counter);
  faulted_ = true;
  return currentResult(status, record);
}

SignalEpochGateResult
SignalEpochGate::accept(const PublishedSignalRecord &record) noexcept {
  active_epoch_ = record.output_epoch;
  last_publication_sequence_ = record.publication_sequence;
  last_kinetic_sequence_ = record.kinetic_sequence;
  has_record_ = true;
  saturatingIncrement(counters_.accepted);
  return currentResult(SignalEpochGateStatus::Accepted, record);
}

SignalEpochGateResult SignalEpochGate::currentResult(
    const SignalEpochGateStatus status,
    const PublishedSignalRecord &record) const noexcept {
  SignalEpochGateResult result{};
  result.status = status;
  result.record = record;
  result.active_epoch = active_epoch_;
  result.pending_epoch = pendingEpoch();
  return result;
}

void SignalEpochGate::saturatingIncrement(std::uint64_t &value) noexcept {
  if (value != std::numeric_limits<std::uint64_t>::max()) {
    ++value;
  }
}

} // namespace kinetic::signal
