#include "kinetic/signal/UnixDatagramSignalSessionBinding.h"

namespace kinetic::signal {
namespace {

UnixDatagramSignalSessionBindingResult
result(const UnixDatagramSignalSessionBindingStatus status,
       const SignalSessionOffer &offer) noexcept {
  return {status, offer.session_id, offer.transport_generation};
}

} // namespace

UnixDatagramSignalSessionBindingResult
startSessionBoundReceiver(SignalSessionReceiver &session,
                          UnixDatagramSignalReceiver &receiver) noexcept {
  const SignalSessionOffer &offer = session.offer();
  if (session.state() != SignalSessionState::Active) {
    return result(UnixDatagramSignalSessionBindingStatus::SessionNotActive,
                  offer);
  }
  if (!receiver.configured() || receiver.running()) {
    return result(UnixDatagramSignalSessionBindingStatus::ComponentNotQuiescent,
                  offer);
  }
  if (receiver.generation() != offer.transport_generation) {
    return result(UnixDatagramSignalSessionBindingStatus::GenerationMismatch,
                  offer);
  }
  if (!receiver.seedContinuityQuiescent(offer.output_epoch,
                                        offer.last_publication_sequence,
                                        offer.last_kinetic_sequence)) {
    return result(
        UnixDatagramSignalSessionBindingStatus::ContinuitySeedRejected, offer);
  }
  if (receiver.start().status != UnixDatagramSignalReceiveStatus::Started) {
    return result(UnixDatagramSignalSessionBindingStatus::ReceiverStartRejected,
                  offer);
  }
  return result(UnixDatagramSignalSessionBindingStatus::ReceiverStarted, offer);
}

UnixDatagramSignalSessionBindingResult
startSessionBoundSender(SignalSessionSender &session,
                        UnixDatagramSignalEndpoint &endpoint,
                        SignalTransportPump &pump) noexcept {
  const SignalSessionOffer &offer = session.offer();
  if (session.state() != SignalSessionState::Active) {
    return result(UnixDatagramSignalSessionBindingStatus::SessionNotActive,
                  offer);
  }
  if (!endpoint.configured() || endpoint.running() ||
      pump.lifecycle() != SignalTransportLifecycle::Stopped) {
    return result(UnixDatagramSignalSessionBindingStatus::ComponentNotQuiescent,
                  offer);
  }
  if (endpoint.generation() != offer.transport_generation) {
    return result(UnixDatagramSignalSessionBindingStatus::GenerationMismatch,
                  offer);
  }
  if (pump.start().status != SignalTransportPumpStatus::Started) {
    return result(UnixDatagramSignalSessionBindingStatus::PumpStartRejected,
                  offer);
  }
  return result(UnixDatagramSignalSessionBindingStatus::SenderStarted, offer);
}

} // namespace kinetic::signal
