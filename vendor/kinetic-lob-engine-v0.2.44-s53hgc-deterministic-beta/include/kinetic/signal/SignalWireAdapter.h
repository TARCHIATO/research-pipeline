#pragma once

#include "kinetic/ipc/SpscRing.h"
#include "kinetic/signal/SignalOutputConsumer.h"
#include "kinetic/signal/SignalWireCodec.h"

#include <cstddef>
#include <cstdint>
#include <limits>

namespace kinetic::signal {

enum class SignalWireAdapterStatus : std::uint8_t {
  Forwarded = 0,
  InputEmpty = 1,
  ResetRequired = 2,
  ResetPending = 3,
  SinkBackpressure = 4,
  InputFaulted = 5,
  InputRejected = 6,
  ResetAcknowledgementRejected = 7,
  CodecRejected = 8,
  AdapterFaulted = 9,
};

struct SignalWireAdapterResult final {
  SignalWireAdapterStatus status{SignalWireAdapterStatus::InputEmpty};
  SignalOutputConsumerResult consumer{};
  SignalWireCodecResult codec{};
  SignalWireFrame frame{};

  [[nodiscard]] bool forwarded() const noexcept {
    return status == SignalWireAdapterStatus::Forwarded;
  }
};

enum class SignalWirePopStatus : std::uint8_t {
  Popped = 0,
  Empty = 1,
};

struct SignalWirePopResult final {
  SignalWirePopStatus status{SignalWirePopStatus::Empty};
  SignalWireFrame frame{};

  [[nodiscard]] bool popped() const noexcept {
    return status == SignalWirePopStatus::Popped;
  }
};

struct SignalWireAdapterProducerCounters final {
  std::uint64_t poll_attempts{};
  std::uint64_t forwarded{};
  std::uint64_t input_empty{};
  std::uint64_t reset_required{};
  std::uint64_t reset_pending{};
  std::uint64_t sink_backpressure{};
  std::uint64_t input_faulted{};
  std::uint64_t input_rejected{};
  std::uint64_t acknowledgement_attempts{};
  std::uint64_t acknowledgement_rejected{};
  std::uint64_t codec_rejected{};
  std::uint64_t faulted_rejections{};
  std::uint64_t quiescent_recoveries{};
  std::uint64_t invalid_quiescent_recoveries{};
};

struct SignalWireAdapterConsumerCounters final {
  std::uint64_t pop_attempts{};
  std::uint64_t popped{};
  std::uint64_t empty{};
};

template <std::size_t WireCapacity> class SignalWireAdapter final {
public:
  static_assert(WireCapacity > 1U);
  static_assert((WireCapacity & (WireCapacity - 1U)) == 0U,
                "wire queue capacity must be a power of two");

  template <std::size_t InputCapacity>
  [[nodiscard]] SignalWireAdapterResult
  poll(BoundedSignalPublicationQueue<InputCapacity> &input) noexcept {
    saturatingIncrement(producer_counters_.poll_attempts);
    if (faulted_) {
      saturatingIncrement(producer_counters_.faulted_rejections);
      return makeResult(SignalWireAdapterStatus::AdapterFaulted);
    }
    if (has_pending_frame_) {
      return flushPending();
    }

    const SignalOutputConsumerResult consumed = consumer_.poll(input);
    switch (consumed.status) {
    case SignalOutputConsumerStatus::Accepted:
      return encodeAndForward(consumed);
    case SignalOutputConsumerStatus::Empty:
      saturatingIncrement(producer_counters_.input_empty);
      return makeResult(SignalWireAdapterStatus::InputEmpty, consumed);
    case SignalOutputConsumerStatus::ResetRequired:
      saturatingIncrement(producer_counters_.reset_required);
      return makeResult(SignalWireAdapterStatus::ResetRequired, consumed);
    case SignalOutputConsumerStatus::ResetPending:
      saturatingIncrement(producer_counters_.reset_pending);
      return makeResult(SignalWireAdapterStatus::ResetPending, consumed);
    case SignalOutputConsumerStatus::QueueFaulted:
    case SignalOutputConsumerStatus::ConsumerFaulted:
      faulted_ = true;
      saturatingIncrement(producer_counters_.input_faulted);
      return makeResult(SignalWireAdapterStatus::InputFaulted, consumed);
    case SignalOutputConsumerStatus::QueueRejected:
    case SignalOutputConsumerStatus::EpochGateRejected:
      faulted_ = true;
      saturatingIncrement(producer_counters_.input_rejected);
      return makeResult(SignalWireAdapterStatus::InputRejected, consumed);
    case SignalOutputConsumerStatus::ResetAcknowledgementRejected:
      saturatingIncrement(producer_counters_.acknowledgement_rejected);
      return makeResult(SignalWireAdapterStatus::ResetAcknowledgementRejected,
                        consumed);
    }
    faulted_ = true;
    saturatingIncrement(producer_counters_.input_rejected);
    return makeResult(SignalWireAdapterStatus::InputRejected, consumed);
  }

  [[nodiscard]] SignalWireAdapterResult
  acknowledgeReset(const std::uint64_t output_epoch) noexcept {
    saturatingIncrement(producer_counters_.acknowledgement_attempts);
    if (faulted_) {
      saturatingIncrement(producer_counters_.faulted_rejections);
      return makeResult(SignalWireAdapterStatus::AdapterFaulted);
    }
    if (has_pending_frame_) {
      return flushPending();
    }
    const SignalOutputConsumerResult acknowledged =
        consumer_.acknowledgeReset(output_epoch);
    if (!acknowledged.accepted()) {
      saturatingIncrement(producer_counters_.acknowledgement_rejected);
      return makeResult(SignalWireAdapterStatus::ResetAcknowledgementRejected,
                        acknowledged);
    }
    return encodeAndForward(acknowledged);
  }

  [[nodiscard]] SignalWirePopResult tryPopWire() noexcept {
    saturatingIncrement(consumer_counters_.pop_attempts);
    SignalWirePopResult result{};
    if (!wire_queue_.tryPop(result.frame)) {
      saturatingIncrement(consumer_counters_.empty);
      return result;
    }
    result.status = SignalWirePopStatus::Popped;
    saturatingIncrement(consumer_counters_.popped);
    return result;
  }

  // Input producer, adapter producer and wire consumer must all be stopped.
  [[nodiscard]] bool
  recoverQuiescent(const std::uint64_t output_epoch,
                   const std::uint64_t last_publication_sequence,
                   const std::uint64_t last_kinetic_sequence) noexcept {
    if (!consumer_.seedQuiescent(output_epoch, last_publication_sequence,
                                 last_kinetic_sequence)) {
      saturatingIncrement(producer_counters_.invalid_quiescent_recoveries);
      return false;
    }
    wire_queue_.resetQuiescent();
    pending_frame_ = {};
    has_pending_frame_ = false;
    faulted_ = false;
    saturatingIncrement(producer_counters_.quiescent_recoveries);
    return true;
  }

  [[nodiscard]] bool faulted() const noexcept { return faulted_; }
  [[nodiscard]] bool hasPendingFrame() const noexcept {
    return has_pending_frame_;
  }
  [[nodiscard]] std::uint64_t wireSize() const noexcept {
    return wire_queue_.size();
  }
  [[nodiscard]] const SignalOutputConsumer &inputConsumer() const noexcept {
    return consumer_;
  }
  [[nodiscard]] const SignalWireAdapterProducerCounters &
  producerCounters() const noexcept {
    return producer_counters_;
  }
  [[nodiscard]] const SignalWireAdapterConsumerCounters &
  consumerCounters() const noexcept {
    return consumer_counters_;
  }

private:
  [[nodiscard]] SignalWireAdapterResult
  encodeAndForward(const SignalOutputConsumerResult &consumed) noexcept {
    SignalWireFrame staged{};
    const SignalWireCodecResult encoded =
        encodeSignalWireFrame(consumed.record, staged);
    if (!encoded.valid()) {
      faulted_ = true;
      saturatingIncrement(producer_counters_.codec_rejected);
      return makeResult(SignalWireAdapterStatus::CodecRejected, consumed,
                        encoded);
    }
    pending_frame_ = staged;
    pending_consumer_result_ = consumed;
    pending_codec_result_ = encoded;
    has_pending_frame_ = true;
    return flushPending();
  }

  [[nodiscard]] SignalWireAdapterResult flushPending() noexcept {
    if (!wire_queue_.tryPush(pending_frame_)) {
      saturatingIncrement(producer_counters_.sink_backpressure);
      return makeResult(SignalWireAdapterStatus::SinkBackpressure,
                        pending_consumer_result_, pending_codec_result_,
                        pending_frame_);
    }
    const SignalWireAdapterResult result =
        makeResult(SignalWireAdapterStatus::Forwarded, pending_consumer_result_,
                   pending_codec_result_, pending_frame_);
    pending_frame_ = {};
    pending_consumer_result_ = {};
    pending_codec_result_ = {};
    has_pending_frame_ = false;
    saturatingIncrement(producer_counters_.forwarded);
    return result;
  }

  [[nodiscard]] static SignalWireAdapterResult
  makeResult(const SignalWireAdapterStatus status,
             const SignalOutputConsumerResult &consumer = {},
             const SignalWireCodecResult &codec = {},
             const SignalWireFrame &frame = {}) noexcept {
    return {status, consumer, codec, frame};
  }

  static void saturatingIncrement(std::uint64_t &value) noexcept {
    if (value != std::numeric_limits<std::uint64_t>::max()) {
      ++value;
    }
  }

  ipc::BoundedSpscRing<SignalWireFrame, WireCapacity> wire_queue_{};
  alignas(64) SignalWireFrame pending_frame_{};
  SignalOutputConsumerResult pending_consumer_result_{};
  SignalWireCodecResult pending_codec_result_{};
  bool has_pending_frame_{false};
  bool faulted_{false};
  SignalOutputConsumer consumer_{};
  SignalWireAdapterProducerCounters producer_counters_{};
  alignas(64) SignalWireAdapterConsumerCounters consumer_counters_{};
};

} // namespace kinetic::signal
