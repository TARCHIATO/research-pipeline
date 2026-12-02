#pragma once

#include "kinetic/signal/SignalTransportPump.h"

#include <cstdint>

namespace kinetic::signal {

struct UnixDatagramSignalEndpointCounters final {
  std::uint64_t descriptor_replacement_attempts{};
  std::uint64_t descriptor_replacements{};
  std::uint64_t invalid_descriptors{};
  std::uint64_t starts{};
  std::uint64_t start_rejections{};
  std::uint64_t send_attempts{};
  std::uint64_t sent{};
  std::uint64_t backpressure{};
  std::uint64_t closed{};
  std::uint64_t faults{};
  std::uint64_t stops{};
  std::uint64_t recoveries{};
  std::uint64_t recovery_rejections{};
};

class UnixDatagramSignalEndpoint final {
public:
  UnixDatagramSignalEndpoint() = default;
  UnixDatagramSignalEndpoint(const UnixDatagramSignalEndpoint &) = delete;
  UnixDatagramSignalEndpoint &
  operator=(const UnixDatagramSignalEndpoint &) = delete;
  ~UnixDatagramSignalEndpoint() noexcept;

  // Duplicates a connected AF_UNIX/SOCK_DGRAM descriptor. The endpoint owner
  // and transport pump must be stopped. Existing state changes only on success.
  [[nodiscard]] bool replaceDescriptorQuiescent(int source_descriptor) noexcept;
  [[nodiscard]] bool replaceDescriptorQuiescentAtGeneration(
      int source_descriptor, std::uint64_t target_generation) noexcept;
  [[nodiscard]] bool closeQuiescent() noexcept;

  [[nodiscard]] SignalTransportEndpoint endpoint() noexcept;
  [[nodiscard]] bool configured() const noexcept { return descriptor_ >= 0; }
  [[nodiscard]] bool running() const noexcept { return running_; }
  [[nodiscard]] bool faulted() const noexcept { return faulted_; }
  [[nodiscard]] int lastError() const noexcept { return last_error_; }
  [[nodiscard]] std::uint64_t generation() const noexcept {
    return generation_;
  }
  [[nodiscard]] const UnixDatagramSignalEndpointCounters &
  counters() const noexcept {
    return counters_;
  }

private:
  static bool startCallback(void *context) noexcept;
  static SignalTransportSendStatus
  sendCallback(void *context, const SignalWireFrame &frame) noexcept;
  static bool stopCallback(void *context) noexcept;
  static bool recoverCallback(void *context) noexcept;

  [[nodiscard]] bool startImpl() noexcept;
  [[nodiscard]] SignalTransportSendStatus
  sendImpl(const SignalWireFrame &frame) noexcept;
  [[nodiscard]] bool stopImpl() noexcept;
  [[nodiscard]] bool recoverImpl() noexcept;
  void latchFault(int error) noexcept;
  static void saturatingIncrement(std::uint64_t &value) noexcept;

  UnixDatagramSignalEndpointCounters counters_{};
  std::uint64_t generation_{};
  std::uint64_t fault_generation_{};
  int descriptor_{-1};
  int last_error_{};
  bool running_{false};
  bool faulted_{false};
};

} // namespace kinetic::signal
