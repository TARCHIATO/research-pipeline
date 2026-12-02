#pragma once

#include "kinetic/signal/KernelDropCounter.h"
#include "kinetic/signal/SignalEpochGate.h"
#include "kinetic/signal/SignalWireCodec.h"

#include <cstddef>
#include <cstdint>

namespace kinetic::signal {

enum class UnixDatagramSignalReceiveStatus : std::uint8_t {
  Started = 0,
  Stopped = 1,
  Accepted = 2,
  Empty = 3,
  Interrupted = 4,
  ResetRequired = 5,
  ResetPending = 6,
  InvalidDatagramSize = 7,
  DecodeRejected = 8,
  ContinuityRejected = 9,
  TransportFaulted = 10,
  NotConfigured = 11,
  InvalidTransition = 12,
  ResetAcknowledgementRejected = 13,
  KernelOverflowObserved = 14,
};

struct UnixDatagramSignalReceiveResult final {
  UnixDatagramSignalReceiveStatus status{
      UnixDatagramSignalReceiveStatus::NotConfigured};
  SignalWireCodecStatus codec_status{SignalWireCodecStatus::Valid};
  SignalEpochGateStatus epoch_status{SignalEpochGateStatus::Accepted};
  PublishedSignalRecord record{};
  std::uint64_t active_epoch{};
  std::uint64_t pending_epoch{};
  std::size_t datagram_bytes{};
  std::uint64_t kernel_drop_delta{};
  std::uint64_t kernel_drop_total{};
  bool kernel_drop_telemetry_supported{};
  int transport_error{};

  [[nodiscard]] bool accepted() const noexcept {
    return status == UnixDatagramSignalReceiveStatus::Accepted;
  }
};

struct UnixDatagramSignalReceiverCounters final {
  std::uint64_t descriptor_replacement_attempts{};
  std::uint64_t descriptor_replacements{};
  std::uint64_t invalid_descriptors{};
  std::uint64_t starts{};
  std::uint64_t stops{};
  std::uint64_t poll_attempts{};
  std::uint64_t accepted{};
  std::uint64_t empty{};
  std::uint64_t interrupted{};
  std::uint64_t invalid_sizes{};
  std::uint64_t decode_rejections{};
  std::uint64_t reset_required{};
  std::uint64_t reset_pending{};
  std::uint64_t continuity_rejections{};
  std::uint64_t transport_faults{};
  std::uint64_t kernel_drop_capability_enabled{};
  std::uint64_t kernel_drop_capability_unavailable{};
  std::uint64_t kernel_overflow_notifications{};
  std::uint64_t kernel_dropped_datagrams{};
  std::uint64_t reset_acknowledgements{};
  std::uint64_t reset_acknowledgement_rejections{};
  std::uint64_t quiescent_seeds{};
  std::uint64_t invalid_seeds{};
};

class UnixDatagramSignalReceiver final {
public:
  UnixDatagramSignalReceiver() = default;
  UnixDatagramSignalReceiver(const UnixDatagramSignalReceiver &) = delete;
  UnixDatagramSignalReceiver &
  operator=(const UnixDatagramSignalReceiver &) = delete;
  ~UnixDatagramSignalReceiver() noexcept;

  [[nodiscard]] bool replaceDescriptorQuiescent(int source_descriptor) noexcept;
  [[nodiscard]] bool replaceDescriptorQuiescentAtGeneration(
      int source_descriptor, std::uint64_t target_generation) noexcept;
  [[nodiscard]] bool closeQuiescent() noexcept;
  [[nodiscard]] UnixDatagramSignalReceiveResult start() noexcept;
  [[nodiscard]] UnixDatagramSignalReceiveResult stop() noexcept;
  [[nodiscard]] UnixDatagramSignalReceiveResult pollOne() noexcept;
  [[nodiscard]] UnixDatagramSignalReceiveResult
  acknowledgeReset(std::uint64_t output_epoch) noexcept;
  [[nodiscard]] bool
  seedContinuityQuiescent(std::uint64_t output_epoch,
                          std::uint64_t last_publication_sequence,
                          std::uint64_t last_kinetic_sequence) noexcept;

  [[nodiscard]] bool configured() const noexcept { return descriptor_ >= 0; }
  [[nodiscard]] bool running() const noexcept { return running_; }
  [[nodiscard]] std::uint64_t generation() const noexcept {
    return generation_;
  }
  [[nodiscard]] bool faulted() const noexcept {
    return transport_faulted_ || kernel_overflow_faulted_ ||
           epoch_gate_.faulted();
  }
  [[nodiscard]] bool kernelDropTelemetrySupported() const noexcept {
    return kernel_drop_telemetry_supported_;
  }
  [[nodiscard]] const UnixDatagramSignalReceiverCounters &
  counters() const noexcept {
    return counters_;
  }

private:
  [[nodiscard]] UnixDatagramSignalReceiveResult
  result(UnixDatagramSignalReceiveStatus status,
         SignalWireCodecStatus codec_status = SignalWireCodecStatus::Valid,
         SignalEpochGateStatus epoch_status = SignalEpochGateStatus::Accepted,
         const PublishedSignalRecord &record = {},
         std::size_t datagram_bytes = 0U,
         std::uint64_t kernel_drop_delta = 0U) const noexcept;
  static void saturatingIncrement(std::uint64_t &value) noexcept;

  SignalEpochGate epoch_gate_{};
  KernelDropCounter kernel_drop_counter_{};
  UnixDatagramSignalReceiverCounters counters_{};
  std::uint64_t generation_{};
  int descriptor_{-1};
  int last_error_{};
  bool running_{false};
  bool transport_faulted_{false};
  bool kernel_overflow_faulted_{false};
  bool kernel_drop_telemetry_supported_{false};
};

} // namespace kinetic::signal
