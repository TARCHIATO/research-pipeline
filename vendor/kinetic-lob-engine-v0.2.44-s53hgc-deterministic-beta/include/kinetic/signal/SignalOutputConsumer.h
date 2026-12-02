#pragma once

#include "kinetic/signal/SignalEpochGate.h"
#include "kinetic/signal/SignalPublicationQueue.h"

#include <cstddef>
#include <cstdint>

namespace kinetic::signal {

enum class SignalOutputConsumerStatus : std::uint8_t {
  Accepted = 0,
  Empty = 1,
  ResetRequired = 2,
  ResetPending = 3,
  QueueFaulted = 4,
  QueueRejected = 5,
  EpochGateRejected = 6,
  ResetAcknowledgementRejected = 7,
  ConsumerFaulted = 8,
};

struct SignalOutputConsumerResult final {
  SignalOutputConsumerStatus status{SignalOutputConsumerStatus::Empty};
  SignalQueueStatus queue_status{SignalQueueStatus::Empty};
  SignalEpochGateStatus epoch_status{SignalEpochGateStatus::Accepted};
  PublishedSignalRecord record{};
  std::uint64_t active_epoch{};
  std::uint64_t pending_epoch{};

  [[nodiscard]] bool accepted() const noexcept {
    return status == SignalOutputConsumerStatus::Accepted;
  }
};

struct SignalOutputConsumerCounters final {
  std::uint64_t poll_attempts{};
  std::uint64_t accepted{};
  std::uint64_t empty{};
  std::uint64_t reset_required{};
  std::uint64_t reset_pending{};
  std::uint64_t queue_faulted{};
  std::uint64_t queue_rejected{};
  std::uint64_t epoch_gate_rejected{};
  std::uint64_t consumer_faulted{};
  std::uint64_t acknowledgement_attempts{};
  std::uint64_t acknowledgement_accepted{};
  std::uint64_t acknowledgement_rejected{};
  std::uint64_t quiescent_seeds{};
  std::uint64_t invalid_seeds{};
};

class SignalOutputConsumer final {
public:
  template <std::size_t Capacity>
  [[nodiscard]] SignalOutputConsumerResult
  poll(BoundedSignalPublicationQueue<Capacity> &queue) noexcept {
    saturatingIncrement(counters_.poll_attempts);
    if (epoch_gate_.faulted()) {
      saturatingIncrement(counters_.consumer_faulted);
      return currentResult(SignalOutputConsumerStatus::ConsumerFaulted,
                           SignalQueueStatus::Faulted,
                           SignalEpochGateStatus::Faulted);
    }
    if (epoch_gate_.resetPending()) {
      saturatingIncrement(counters_.reset_pending);
      return currentResult(SignalOutputConsumerStatus::ResetPending,
                           SignalQueueStatus::Empty,
                           SignalEpochGateStatus::ResetPending);
    }

    const SignalQueueResult queue_result = queue.tryPop();
    switch (queue_result.status) {
    case SignalQueueStatus::Popped:
      return handleRecord(queue_result.record);
    case SignalQueueStatus::Empty:
      saturatingIncrement(counters_.empty);
      return currentResult(SignalOutputConsumerStatus::Empty,
                           queue_result.status,
                           SignalEpochGateStatus::Accepted);
    case SignalQueueStatus::Faulted:
      saturatingIncrement(counters_.queue_faulted);
      return currentResult(SignalOutputConsumerStatus::QueueFaulted,
                           queue_result.status,
                           SignalEpochGateStatus::Accepted);
    case SignalQueueStatus::Enqueued:
    case SignalQueueStatus::Full:
    case SignalQueueStatus::FullInvalidated:
    case SignalQueueStatus::InvalidRecord:
    case SignalQueueStatus::OutputEpochMismatch:
    case SignalQueueStatus::PublicationSequenceDiscontinuity:
    case SignalQueueStatus::KineticSequenceRegression:
      saturatingIncrement(counters_.queue_rejected);
      return currentResult(SignalOutputConsumerStatus::QueueRejected,
                           queue_result.status, SignalEpochGateStatus::Accepted,
                           queue_result.record);
    }
    saturatingIncrement(counters_.queue_rejected);
    return currentResult(SignalOutputConsumerStatus::QueueRejected,
                         queue_result.status, SignalEpochGateStatus::Accepted,
                         queue_result.record);
  }

  [[nodiscard]] SignalOutputConsumerResult
  acknowledgeReset(std::uint64_t output_epoch) noexcept;

  // The consumer must be stopped. Lifetime counters are retained.
  [[nodiscard]] bool
  seedQuiescent(std::uint64_t output_epoch,
                std::uint64_t last_publication_sequence,
                std::uint64_t last_kinetic_sequence) noexcept;

  [[nodiscard]] bool faulted() const noexcept { return epoch_gate_.faulted(); }
  [[nodiscard]] bool resetPending() const noexcept {
    return epoch_gate_.resetPending();
  }
  [[nodiscard]] const SignalOutputConsumerCounters &counters() const noexcept {
    return counters_;
  }
  [[nodiscard]] const SignalEpochGate &epochGate() const noexcept {
    return epoch_gate_;
  }

private:
  [[nodiscard]] SignalOutputConsumerResult
  handleRecord(const PublishedSignalRecord &record) noexcept;
  [[nodiscard]] SignalOutputConsumerResult
  currentResult(SignalOutputConsumerStatus status,
                SignalQueueStatus queue_status,
                SignalEpochGateStatus epoch_status,
                const PublishedSignalRecord &record = {}) const noexcept;
  static void saturatingIncrement(std::uint64_t &value) noexcept;

  SignalEpochGate epoch_gate_{};
  SignalOutputConsumerCounters counters_{};
};

} // namespace kinetic::signal
