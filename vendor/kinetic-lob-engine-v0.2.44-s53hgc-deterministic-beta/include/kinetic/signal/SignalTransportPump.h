#pragma once

#include "kinetic/signal/SignalQuarantineArchive.h"
#include "kinetic/signal/SignalWireAdapter.h"

#include <cstdint>
#include <limits>

namespace kinetic::signal {

enum class SignalTransportSendStatus : std::uint8_t {
  Sent = 0,
  Backpressure = 1,
  Closed = 2,
  Faulted = 3,
};

using SignalTransportStartFunction = bool (*)(void *) noexcept;
using SignalTransportSendFunction =
    SignalTransportSendStatus (*)(void *, const SignalWireFrame &) noexcept;
using SignalTransportStopFunction = bool (*)(void *) noexcept;
using SignalTransportRecoverFunction = bool (*)(void *) noexcept;

struct SignalTransportEndpoint final {
  void *context{};
  SignalTransportStartFunction start{};
  SignalTransportSendFunction try_send{};
  SignalTransportStopFunction stop{};
  SignalTransportRecoverFunction recover{};

  [[nodiscard]] bool valid() const noexcept {
    return context != nullptr && start != nullptr && try_send != nullptr &&
           stop != nullptr && recover != nullptr;
  }
};

enum class SignalTransportLifecycle : std::uint8_t {
  Unconfigured = 0,
  Stopped = 1,
  Running = 2,
  Draining = 3,
  Faulted = 4,
};

enum class SignalTransportPumpStatus : std::uint8_t {
  Configured = 0,
  Started = 1,
  Sent = 2,
  InputEmpty = 3,
  Backpressure = 4,
  DrainRequested = 5,
  DrainComplete = 6,
  TransportClosed = 7,
  TransportFaulted = 8,
  NotConfigured = 9,
  NotRunning = 10,
  InvalidTransition = 11,
  InvalidEndpoint = 12,
  RecoveryRejected = 13,
  PendingFrameQuarantined = 14,
  QuarantineOccupied = 15,
  QuarantineReleased = 16,
  QuarantineReleaseRejected = 17,
};

struct SignalTransportPumpResult final {
  SignalTransportPumpStatus status{SignalTransportPumpStatus::NotConfigured};
  SignalTransportLifecycle lifecycle{SignalTransportLifecycle::Unconfigured};
  bool pending_frame{};

  [[nodiscard]] bool sent() const noexcept {
    return status == SignalTransportPumpStatus::Sent;
  }
};

struct SignalTransportPumpCounters final {
  std::uint64_t configuration_attempts{};
  std::uint64_t configured{};
  std::uint64_t invalid_endpoints{};
  std::uint64_t start_attempts{};
  std::uint64_t started{};
  std::uint64_t start_rejections{};
  std::uint64_t pump_attempts{};
  std::uint64_t sent{};
  std::uint64_t input_empty{};
  std::uint64_t backpressure{};
  std::uint64_t transport_closed{};
  std::uint64_t transport_faults{};
  std::uint64_t drain_requests{};
  std::uint64_t drain_completions{};
  std::uint64_t invalid_transitions{};
  std::uint64_t recovery_attempts{};
  std::uint64_t recoveries{};
  std::uint64_t recovery_rejections{};
  std::uint64_t pending_frame_quarantines{};
  std::uint64_t quarantine_rejections{};
  std::uint64_t quarantine_releases{};
  std::uint64_t quarantine_release_rejections{};
};

class SignalTransportPump final {
public:
  [[nodiscard]] SignalTransportPumpResult
  configureQuiescent(const SignalTransportEndpoint &endpoint) noexcept {
    saturatingIncrement(counters_.configuration_attempts);
    if (!endpoint.valid()) {
      saturatingIncrement(counters_.invalid_endpoints);
      return result(SignalTransportPumpStatus::InvalidEndpoint);
    }
    if ((lifecycle_ != SignalTransportLifecycle::Unconfigured &&
         lifecycle_ != SignalTransportLifecycle::Stopped) ||
        has_pending_frame_) {
      saturatingIncrement(counters_.invalid_transitions);
      return result(SignalTransportPumpStatus::InvalidTransition);
    }
    endpoint_ = endpoint;
    lifecycle_ = SignalTransportLifecycle::Stopped;
    saturatingIncrement(counters_.configured);
    return result(SignalTransportPumpStatus::Configured);
  }

  [[nodiscard]] SignalTransportPumpResult start() noexcept {
    saturatingIncrement(counters_.start_attempts);
    if (lifecycle_ == SignalTransportLifecycle::Unconfigured) {
      saturatingIncrement(counters_.start_rejections);
      return result(SignalTransportPumpStatus::NotConfigured);
    }
    if (lifecycle_ != SignalTransportLifecycle::Stopped) {
      saturatingIncrement(counters_.start_rejections);
      return result(SignalTransportPumpStatus::InvalidTransition);
    }
    if (!endpoint_.start(endpoint_.context)) {
      lifecycle_ = SignalTransportLifecycle::Faulted;
      saturatingIncrement(counters_.transport_faults);
      return result(SignalTransportPumpStatus::TransportFaulted);
    }
    lifecycle_ = SignalTransportLifecycle::Running;
    saturatingIncrement(counters_.started);
    return result(SignalTransportPumpStatus::Started);
  }

  [[nodiscard]] SignalTransportPumpResult requestDrain() noexcept {
    if (lifecycle_ != SignalTransportLifecycle::Running) {
      saturatingIncrement(counters_.invalid_transitions);
      return result(SignalTransportPumpStatus::InvalidTransition);
    }
    lifecycle_ = SignalTransportLifecycle::Draining;
    saturatingIncrement(counters_.drain_requests);
    return result(SignalTransportPumpStatus::DrainRequested);
  }

  template <std::size_t WireCapacity>
  [[nodiscard]] SignalTransportPumpResult
  pumpOne(SignalWireAdapter<WireCapacity> &adapter) noexcept {
    saturatingIncrement(counters_.pump_attempts);
    if (lifecycle_ == SignalTransportLifecycle::Unconfigured) {
      return result(SignalTransportPumpStatus::NotConfigured);
    }
    if (lifecycle_ != SignalTransportLifecycle::Running &&
        lifecycle_ != SignalTransportLifecycle::Draining) {
      return result(SignalTransportPumpStatus::NotRunning);
    }
    if (!has_pending_frame_) {
      const SignalWirePopResult popped = adapter.tryPopWire();
      if (!popped.popped()) {
        if (lifecycle_ == SignalTransportLifecycle::Draining) {
          return completeDrain();
        }
        saturatingIncrement(counters_.input_empty);
        return result(SignalTransportPumpStatus::InputEmpty);
      }
      pending_frame_ = popped.frame;
      has_pending_frame_ = true;
    }
    return sendPending();
  }

  // Transport owner and wire producer must be stopped. A pending frame is
  // retained and retried after the next successful start.
  [[nodiscard]] SignalTransportPumpResult recoverQuiescent() noexcept {
    saturatingIncrement(counters_.recovery_attempts);
    if (lifecycle_ != SignalTransportLifecycle::Stopped &&
        lifecycle_ != SignalTransportLifecycle::Faulted) {
      saturatingIncrement(counters_.recovery_rejections);
      return result(SignalTransportPumpStatus::InvalidTransition);
    }
    if (!endpoint_.valid() || !endpoint_.recover(endpoint_.context)) {
      lifecycle_ = SignalTransportLifecycle::Faulted;
      saturatingIncrement(counters_.recovery_rejections);
      return result(SignalTransportPumpStatus::RecoveryRejected);
    }
    lifecycle_ = SignalTransportLifecycle::Stopped;
    saturatingIncrement(counters_.recoveries);
    return result(SignalTransportPumpStatus::Configured);
  }

  // The retained frame is preserved for audit or replay and can never be
  // overwritten. The supervisor must establish a separate recovery boundary.
  [[nodiscard]] SignalTransportPumpResult
  quarantinePendingQuiescent() noexcept {
    if ((lifecycle_ != SignalTransportLifecycle::Stopped &&
         lifecycle_ != SignalTransportLifecycle::Faulted) ||
        !has_pending_frame_) {
      saturatingIncrement(counters_.invalid_transitions);
      return result(SignalTransportPumpStatus::InvalidTransition);
    }
    if (has_quarantined_frame_) {
      saturatingIncrement(counters_.quarantine_rejections);
      return result(SignalTransportPumpStatus::QuarantineOccupied);
    }
    quarantined_frame_ = pending_frame_;
    has_quarantined_frame_ = true;
    pending_frame_ = {};
    has_pending_frame_ = false;
    saturatingIncrement(counters_.pending_frame_quarantines);
    return result(SignalTransportPumpStatus::PendingFrameQuarantined);
  }

  [[nodiscard]] SignalTransportPumpResult releaseQuarantinedFrameQuiescent(
      const SignalQuarantineArchiveRequest &request,
      const SignalQuarantineArchiveReceipt &receipt) noexcept {
    if ((lifecycle_ != SignalTransportLifecycle::Stopped &&
         lifecycle_ != SignalTransportLifecycle::Faulted) ||
        !has_quarantined_frame_ ||
        !validateSignalQuarantineArchiveRequest(request, quarantined_frame_) ||
        !validateSignalQuarantineArchiveReceipt(request, receipt)) {
      saturatingIncrement(counters_.quarantine_release_rejections);
      return result(SignalTransportPumpStatus::QuarantineReleaseRejected);
    }
    quarantined_frame_ = {};
    has_quarantined_frame_ = false;
    saturatingIncrement(counters_.quarantine_releases);
    return result(SignalTransportPumpStatus::QuarantineReleased);
  }

  [[nodiscard]] SignalTransportLifecycle lifecycle() const noexcept {
    return lifecycle_;
  }
  [[nodiscard]] bool hasPendingFrame() const noexcept {
    return has_pending_frame_;
  }
  [[nodiscard]] bool hasQuarantinedFrame() const noexcept {
    return has_quarantined_frame_;
  }
  [[nodiscard]] const SignalWireFrame &quarantinedFrame() const noexcept {
    return quarantined_frame_;
  }
  [[nodiscard]] const SignalTransportPumpCounters &counters() const noexcept {
    return counters_;
  }

private:
  [[nodiscard]] SignalTransportPumpResult sendPending() noexcept {
    switch (endpoint_.try_send(endpoint_.context, pending_frame_)) {
    case SignalTransportSendStatus::Sent:
      pending_frame_ = {};
      has_pending_frame_ = false;
      saturatingIncrement(counters_.sent);
      return result(SignalTransportPumpStatus::Sent);
    case SignalTransportSendStatus::Backpressure:
      saturatingIncrement(counters_.backpressure);
      return result(SignalTransportPumpStatus::Backpressure);
    case SignalTransportSendStatus::Closed:
      lifecycle_ = SignalTransportLifecycle::Stopped;
      saturatingIncrement(counters_.transport_closed);
      return result(SignalTransportPumpStatus::TransportClosed);
    case SignalTransportSendStatus::Faulted:
      lifecycle_ = SignalTransportLifecycle::Faulted;
      saturatingIncrement(counters_.transport_faults);
      return result(SignalTransportPumpStatus::TransportFaulted);
    }
    lifecycle_ = SignalTransportLifecycle::Faulted;
    saturatingIncrement(counters_.transport_faults);
    return result(SignalTransportPumpStatus::TransportFaulted);
  }

  [[nodiscard]] SignalTransportPumpResult completeDrain() noexcept {
    if (!endpoint_.stop(endpoint_.context)) {
      lifecycle_ = SignalTransportLifecycle::Faulted;
      saturatingIncrement(counters_.transport_faults);
      return result(SignalTransportPumpStatus::TransportFaulted);
    }
    lifecycle_ = SignalTransportLifecycle::Stopped;
    saturatingIncrement(counters_.drain_completions);
    return result(SignalTransportPumpStatus::DrainComplete);
  }

  [[nodiscard]] SignalTransportPumpResult
  result(const SignalTransportPumpStatus status) const noexcept {
    return {status, lifecycle_, has_pending_frame_};
  }

  static void saturatingIncrement(std::uint64_t &value) noexcept {
    if (value != std::numeric_limits<std::uint64_t>::max()) {
      ++value;
    }
  }

  SignalTransportEndpoint endpoint_{};
  SignalWireFrame pending_frame_{};
  SignalWireFrame quarantined_frame_{};
  SignalTransportPumpCounters counters_{};
  SignalTransportLifecycle lifecycle_{SignalTransportLifecycle::Unconfigured};
  bool has_pending_frame_{false};
  bool has_quarantined_frame_{false};
};

} // namespace kinetic::signal
