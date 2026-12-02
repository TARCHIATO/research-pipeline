#pragma once

#include "kinetic/ipc/SpscRing.h"
#include "kinetic/signal/SignalPublication.h"

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace kinetic::signal {

enum class SignalQueueStatus : std::uint8_t {
  Enqueued = 0,
  Popped = 1,
  Empty = 2,
  Full = 3,
  FullInvalidated = 4,
  InvalidRecord = 5,
  OutputEpochMismatch = 6,
  PublicationSequenceDiscontinuity = 7,
  KineticSequenceRegression = 8,
  Faulted = 9,
};

struct SignalQueueResult final {
  SignalQueueStatus status{SignalQueueStatus::Empty};
  PublishedSignalRecord record{};

  [[nodiscard]] bool enqueued() const noexcept {
    return status == SignalQueueStatus::Enqueued;
  }
  [[nodiscard]] bool popped() const noexcept {
    return status == SignalQueueStatus::Popped;
  }
};

struct SignalQueueProducerCounters final {
  std::uint64_t attempts{};
  std::uint64_t enqueued{};
  std::uint64_t full_invalidations{};
  std::uint64_t invalid_records{};
  std::uint64_t output_epoch_mismatches{};
  std::uint64_t publication_discontinuities{};
  std::uint64_t kinetic_regressions{};
  std::uint64_t faulted_rejections{};
  std::uint64_t quiescent_recoveries{};
  std::uint64_t invalid_quiescent_recoveries{};
};

struct SignalQueueConsumerCounters final {
  std::uint64_t attempts{};
  std::uint64_t popped{};
  std::uint64_t empty{};
  std::uint64_t invalid_records{};
  std::uint64_t output_epoch_mismatches{};
  std::uint64_t publication_discontinuities{};
  std::uint64_t kinetic_regressions{};
  std::uint64_t faulted_rejections{};
};

template <std::size_t Capacity> class BoundedSignalPublicationQueue final {
public:
  static_assert(Capacity > 1U);
  static_assert((Capacity & (Capacity - 1U)) == 0U,
                "signal queue capacity must be a power of two");
  static_assert(std::atomic<bool>::is_always_lock_free,
                "signal queue fault latch must be lock-free");

  [[nodiscard]] bool producerReady() const noexcept {
    return !faulted() && ring_.size() < Capacity;
  }

  [[nodiscard]] SignalQueueResult
  tryEnqueue(const PublishedSignalRecord &record) noexcept {
    saturatingIncrement(producer_counters_.attempts);
    SignalQueueResult result{};
    result.record = record;
    if (faulted()) {
      result.status = SignalQueueStatus::Faulted;
      saturatingIncrement(producer_counters_.faulted_rejections);
      return result;
    }
    if (!SignalPublisher::verify(record)) {
      return invalidateProducer(result, SignalQueueStatus::InvalidRecord,
                                producer_counters_.invalid_records);
    }
    if (record.output_epoch != producer_output_epoch_) {
      return invalidateProducer(result, SignalQueueStatus::OutputEpochMismatch,
                                producer_counters_.output_epoch_mismatches);
    }
    const std::uint64_t expected_publication =
        has_producer_record_ ? last_producer_publication_sequence_ + 1U : 1U;
    if (record.publication_sequence != expected_publication) {
      return invalidateProducer(
          result, SignalQueueStatus::PublicationSequenceDiscontinuity,
          producer_counters_.publication_discontinuities);
    }
    if (has_producer_record_ &&
        record.kinetic_sequence <= last_producer_kinetic_sequence_) {
      return invalidateProducer(result,
                                SignalQueueStatus::KineticSequenceRegression,
                                producer_counters_.kinetic_regressions);
    }
    if (!ring_.tryPush(record)) {
      return invalidateProducer(result, SignalQueueStatus::FullInvalidated,
                                producer_counters_.full_invalidations);
    }
    last_producer_publication_sequence_ = record.publication_sequence;
    last_producer_kinetic_sequence_ = record.kinetic_sequence;
    has_producer_record_ = true;
    result.status = SignalQueueStatus::Enqueued;
    saturatingIncrement(producer_counters_.enqueued);
    return result;
  }

  [[nodiscard]] SignalQueueResult tryPop() noexcept {
    saturatingIncrement(consumer_counters_.attempts);
    SignalQueueResult result{};
    if (faulted()) {
      result.status = SignalQueueStatus::Faulted;
      saturatingIncrement(consumer_counters_.faulted_rejections);
      return result;
    }
    if (!ring_.tryPop(result.record)) {
      result.status = SignalQueueStatus::Empty;
      saturatingIncrement(consumer_counters_.empty);
      return result;
    }
    if (!SignalPublisher::verify(result.record)) {
      return invalidateConsumer(result, SignalQueueStatus::InvalidRecord,
                                consumer_counters_.invalid_records);
    }
    if (result.record.output_epoch != consumer_output_epoch_) {
      return invalidateConsumer(result, SignalQueueStatus::OutputEpochMismatch,
                                consumer_counters_.output_epoch_mismatches);
    }
    const std::uint64_t expected_publication =
        has_consumer_record_ ? last_consumer_publication_sequence_ + 1U : 1U;
    if (result.record.publication_sequence != expected_publication) {
      return invalidateConsumer(
          result, SignalQueueStatus::PublicationSequenceDiscontinuity,
          consumer_counters_.publication_discontinuities);
    }
    if (has_consumer_record_ &&
        result.record.kinetic_sequence <= last_consumer_kinetic_sequence_) {
      return invalidateConsumer(result,
                                SignalQueueStatus::KineticSequenceRegression,
                                consumer_counters_.kinetic_regressions);
    }
    last_consumer_publication_sequence_ = result.record.publication_sequence;
    last_consumer_kinetic_sequence_ = result.record.kinetic_sequence;
    has_consumer_record_ = true;
    result.status = SignalQueueStatus::Popped;
    saturatingIncrement(consumer_counters_.popped);
    return result;
  }

  [[nodiscard]] bool faulted() const noexcept {
    return faulted_.load(std::memory_order_acquire);
  }
  [[nodiscard]] std::uint64_t size() const noexcept { return ring_.size(); }
  [[nodiscard]] constexpr std::size_t capacity() const noexcept {
    return Capacity;
  }

  // Producer and consumer must both be stopped. Lifetime counters are retained.
  [[nodiscard]] bool
  recoverQuiescent(const std::uint64_t last_publication_sequence = 0U,
                   const std::uint64_t last_kinetic_sequence = 0U,
                   const std::uint64_t output_epoch = 1U) noexcept {
    const bool empty_seed =
        last_publication_sequence == 0U && last_kinetic_sequence == 0U;
    const bool valid_seed = last_publication_sequence != 0U &&
                            last_kinetic_sequence != 0U &&
                            last_publication_sequence != UINT64_MAX &&
                            last_kinetic_sequence != UINT64_MAX;
    if ((!empty_seed && !valid_seed) || output_epoch == 0U) {
      saturatingIncrement(producer_counters_.invalid_quiescent_recoveries);
      return false;
    }
    ring_.resetQuiescent();
    last_producer_publication_sequence_ = last_publication_sequence;
    last_producer_kinetic_sequence_ = last_kinetic_sequence;
    last_consumer_publication_sequence_ = last_publication_sequence;
    last_consumer_kinetic_sequence_ = last_kinetic_sequence;
    producer_output_epoch_ = output_epoch;
    consumer_output_epoch_ = output_epoch;
    has_producer_record_ = !empty_seed;
    has_consumer_record_ = !empty_seed;
    faulted_.store(false, std::memory_order_release);
    saturatingIncrement(producer_counters_.quiescent_recoveries);
    return true;
  }

  // Each accessor is safe only on its owning thread or while quiescent.
  [[nodiscard]] const SignalQueueProducerCounters &
  producerCounters() const noexcept {
    return producer_counters_;
  }
  [[nodiscard]] const SignalQueueConsumerCounters &
  consumerCounters() const noexcept {
    return consumer_counters_;
  }

private:
  static void saturatingIncrement(std::uint64_t &value) noexcept {
    if (value != UINT64_MAX) {
      ++value;
    }
  }

  SignalQueueResult invalidateProducer(SignalQueueResult result,
                                       const SignalQueueStatus status,
                                       std::uint64_t &counter) noexcept {
    result.status = status;
    saturatingIncrement(counter);
    faulted_.store(true, std::memory_order_release);
    return result;
  }

  SignalQueueResult invalidateConsumer(SignalQueueResult result,
                                       const SignalQueueStatus status,
                                       std::uint64_t &counter) noexcept {
    result.status = status;
    saturatingIncrement(counter);
    faulted_.store(true, std::memory_order_release);
    return result;
  }

  ipc::BoundedSpscRing<PublishedSignalRecord, Capacity> ring_{};
  alignas(64) std::atomic<bool> faulted_{false};
  alignas(64) std::uint64_t last_producer_publication_sequence_{};
  std::uint64_t last_producer_kinetic_sequence_{};
  std::uint64_t producer_output_epoch_{1U};
  bool has_producer_record_{false};
  SignalQueueProducerCounters producer_counters_{};
  alignas(64) std::uint64_t last_consumer_publication_sequence_{};
  std::uint64_t last_consumer_kinetic_sequence_{};
  std::uint64_t consumer_output_epoch_{1U};
  bool has_consumer_record_{false};
  SignalQueueConsumerCounters consumer_counters_{};
};

} // namespace kinetic::signal
