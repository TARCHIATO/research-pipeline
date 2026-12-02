#pragma once

#include "kinetic/signal/SignalTransportSession.h"
#include "kinetic/signal/UnixDatagramSignalEndpoint.h"
#include "kinetic/signal/UnixDatagramSignalReceiver.h"

#include <cstdint>

namespace kinetic::signal {

enum class UnixDatagramSignalSessionBindingStatus : std::uint8_t {
  ReceiverStarted = 0,
  SenderStarted = 1,
  SessionNotActive = 2,
  ComponentNotQuiescent = 3,
  GenerationMismatch = 4,
  ContinuitySeedRejected = 5,
  ReceiverStartRejected = 6,
  PumpStartRejected = 7,
};

struct UnixDatagramSignalSessionBindingResult final {
  UnixDatagramSignalSessionBindingStatus status{
      UnixDatagramSignalSessionBindingStatus::SessionNotActive};
  std::uint64_t session_id{};
  std::uint64_t transport_generation{};

  [[nodiscard]] bool started() const noexcept {
    return status == UnixDatagramSignalSessionBindingStatus::ReceiverStarted ||
           status == UnixDatagramSignalSessionBindingStatus::SenderStarted;
  }
};

[[nodiscard]] UnixDatagramSignalSessionBindingResult
startSessionBoundReceiver(SignalSessionReceiver &session,
                          UnixDatagramSignalReceiver &receiver) noexcept;

[[nodiscard]] UnixDatagramSignalSessionBindingResult
startSessionBoundSender(SignalSessionSender &session,
                        UnixDatagramSignalEndpoint &endpoint,
                        SignalTransportPump &pump) noexcept;

} // namespace kinetic::signal
