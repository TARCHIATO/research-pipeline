#include "kinetic/signal/UnixDatagramSignalReceiver.h"

#include <array>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <span>
#include <sys/socket.h>
#include <unistd.h>

namespace kinetic::signal {
namespace {

bool configureDuplicate(const int descriptor,
                        bool &drop_telemetry_supported) noexcept {
  int socket_type = 0;
  socklen_t socket_type_size = sizeof(socket_type);
  sockaddr_storage peer{};
  socklen_t peer_size = sizeof(peer);
  if (::getsockopt(descriptor, SOL_SOCKET, SO_TYPE, &socket_type,
                   &socket_type_size) != 0 ||
      socket_type != SOCK_DGRAM ||
      ::getpeername(descriptor, reinterpret_cast<sockaddr *>(&peer),
                    &peer_size) != 0 ||
      peer.ss_family != AF_UNIX) {
    return false;
  }
  const int status_flags = ::fcntl(descriptor, F_GETFL, 0);
  const int descriptor_flags = ::fcntl(descriptor, F_GETFD, 0);
  if (status_flags < 0 || descriptor_flags < 0 ||
      ::fcntl(descriptor, F_SETFL, status_flags | O_NONBLOCK) != 0 ||
      ::fcntl(descriptor, F_SETFD, descriptor_flags | FD_CLOEXEC) != 0) {
    return false;
  }
  drop_telemetry_supported = false;
#ifdef SO_RXQ_OVFL
  const int enabled = 1;
  drop_telemetry_supported = ::setsockopt(descriptor, SOL_SOCKET, SO_RXQ_OVFL,
                                          &enabled, sizeof(enabled)) == 0;
#endif
  return true;
}

} // namespace

UnixDatagramSignalReceiver::~UnixDatagramSignalReceiver() noexcept {
  if (descriptor_ >= 0) {
    (void)::close(descriptor_);
  }
}

bool UnixDatagramSignalReceiver::replaceDescriptorQuiescent(
    const int source_descriptor) noexcept {
  const std::uint64_t target_generation =
      generation_ == std::numeric_limits<std::uint64_t>::max()
          ? 0U
          : generation_ + 1U;
  return replaceDescriptorQuiescentAtGeneration(source_descriptor,
                                                target_generation);
}

bool UnixDatagramSignalReceiver::replaceDescriptorQuiescentAtGeneration(
    const int source_descriptor,
    const std::uint64_t target_generation) noexcept {
  saturatingIncrement(counters_.descriptor_replacement_attempts);
  if (running_ || source_descriptor < 0 || target_generation == 0U ||
      target_generation <= generation_) {
    saturatingIncrement(counters_.invalid_descriptors);
    return false;
  }
  const int duplicate = ::dup(source_descriptor);
  bool drop_telemetry_supported = false;
  if (duplicate < 0 ||
      !configureDuplicate(duplicate, drop_telemetry_supported)) {
    if (duplicate >= 0) {
      (void)::close(duplicate);
    }
    saturatingIncrement(counters_.invalid_descriptors);
    return false;
  }
  if (descriptor_ >= 0) {
    (void)::close(descriptor_);
  }
  descriptor_ = duplicate;
  generation_ = target_generation;
  kernel_drop_telemetry_supported_ = drop_telemetry_supported;
  kernel_drop_counter_.resetBaseline();
  last_error_ = 0;
  transport_faulted_ = false;
  if (kernel_drop_telemetry_supported_) {
    saturatingIncrement(counters_.kernel_drop_capability_enabled);
  } else {
    saturatingIncrement(counters_.kernel_drop_capability_unavailable);
  }
  saturatingIncrement(counters_.descriptor_replacements);
  return true;
}

bool UnixDatagramSignalReceiver::closeQuiescent() noexcept {
  if (running_) {
    return false;
  }
  if (descriptor_ >= 0) {
    (void)::close(descriptor_);
  }
  descriptor_ = -1;
  last_error_ = 0;
  transport_faulted_ = false;
  kernel_overflow_faulted_ = false;
  kernel_drop_telemetry_supported_ = false;
  kernel_drop_counter_.resetBaseline();
  return true;
}

UnixDatagramSignalReceiveResult UnixDatagramSignalReceiver::start() noexcept {
  if (descriptor_ < 0) {
    return result(UnixDatagramSignalReceiveStatus::NotConfigured);
  }
  if (running_ || faulted()) {
    return result(UnixDatagramSignalReceiveStatus::InvalidTransition);
  }
  running_ = true;
  saturatingIncrement(counters_.starts);
  return result(UnixDatagramSignalReceiveStatus::Started);
}

UnixDatagramSignalReceiveResult UnixDatagramSignalReceiver::stop() noexcept {
  if (!running_) {
    return result(UnixDatagramSignalReceiveStatus::InvalidTransition);
  }
  running_ = false;
  saturatingIncrement(counters_.stops);
  return result(UnixDatagramSignalReceiveStatus::Stopped);
}

UnixDatagramSignalReceiveResult UnixDatagramSignalReceiver::pollOne() noexcept {
  saturatingIncrement(counters_.poll_attempts);
  if (!running_) {
    return result(configured()
                      ? UnixDatagramSignalReceiveStatus::InvalidTransition
                      : UnixDatagramSignalReceiveStatus::NotConfigured);
  }
  if (epoch_gate_.resetPending()) {
    last_error_ = 0;
    saturatingIncrement(counters_.reset_pending);
    return result(UnixDatagramSignalReceiveStatus::ResetPending,
                  SignalWireCodecStatus::Valid,
                  SignalEpochGateStatus::ResetPending);
  }
  if (faulted()) {
    return result(UnixDatagramSignalReceiveStatus::ContinuityRejected,
                  SignalWireCodecStatus::Valid, SignalEpochGateStatus::Faulted);
  }

  last_error_ = 0;
  std::array<std::byte, kSignalWireFrameBytes + 1U> bytes{};
  iovec data{bytes.data(), bytes.size()};
  std::array<std::byte, 64U> control{};
  msghdr message{};
  message.msg_iov = &data;
  message.msg_iovlen = 1U;
  if (kernel_drop_telemetry_supported_) {
    message.msg_control = control.data();
    message.msg_controllen = control.size();
  }
  const ssize_t received = ::recvmsg(descriptor_, &message, MSG_DONTWAIT);
  if (received < 0) {
    last_error_ = errno;
    if (last_error_ == EAGAIN || last_error_ == EWOULDBLOCK) {
      saturatingIncrement(counters_.empty);
      return result(UnixDatagramSignalReceiveStatus::Empty);
    }
    if (last_error_ == EINTR) {
      saturatingIncrement(counters_.interrupted);
      return result(UnixDatagramSignalReceiveStatus::Interrupted);
    }
    running_ = false;
    transport_faulted_ = true;
    saturatingIncrement(counters_.transport_faults);
    return result(UnixDatagramSignalReceiveStatus::TransportFaulted);
  }
  const std::size_t size = static_cast<std::size_t>(received);
  std::uint64_t kernel_drop_delta = 0U;
#ifdef SO_RXQ_OVFL
  if (kernel_drop_telemetry_supported_) {
    for (cmsghdr *header = CMSG_FIRSTHDR(&message); header != nullptr;
         header = CMSG_NXTHDR(&message, header)) {
      if (header->cmsg_level == SOL_SOCKET &&
          header->cmsg_type == SO_RXQ_OVFL &&
          header->cmsg_len >= CMSG_LEN(sizeof(std::uint32_t))) {
        std::uint32_t counter = 0U;
        std::memcpy(&counter, CMSG_DATA(header), sizeof(counter));
        const KernelDropObservation observed =
            kernel_drop_counter_.observe(counter);
        kernel_drop_delta = observed.delta;
        break;
      }
    }
  }
#endif
  if (kernel_drop_delta != 0U) {
    kernel_overflow_faulted_ = true;
    running_ = false;
    saturatingIncrement(counters_.kernel_overflow_notifications);
    const std::uint64_t room = std::numeric_limits<std::uint64_t>::max() -
                               counters_.kernel_dropped_datagrams;
    counters_.kernel_dropped_datagrams +=
        kernel_drop_delta > room ? room : kernel_drop_delta;
    return result(UnixDatagramSignalReceiveStatus::KernelOverflowObserved,
                  SignalWireCodecStatus::Valid, SignalEpochGateStatus::Accepted,
                  {}, size, kernel_drop_delta);
  }
  if (size != kSignalWireFrameBytes) {
    saturatingIncrement(counters_.invalid_sizes);
    return result(UnixDatagramSignalReceiveStatus::InvalidDatagramSize,
                  SignalWireCodecStatus::SizeMismatch,
                  SignalEpochGateStatus::Accepted, {}, size);
  }

  PublishedSignalRecord record{};
  const SignalWireCodecResult decoded = decodeSignalWireFrame(
      std::span<const std::byte>(bytes.data(), kSignalWireFrameBytes), record);
  if (!decoded.valid()) {
    saturatingIncrement(counters_.decode_rejections);
    return result(UnixDatagramSignalReceiveStatus::DecodeRejected,
                  decoded.status, SignalEpochGateStatus::Accepted, {}, size);
  }
  const SignalEpochGateResult observed = epoch_gate_.observe(record);
  if (observed.accepted()) {
    saturatingIncrement(counters_.accepted);
    return result(UnixDatagramSignalReceiveStatus::Accepted, decoded.status,
                  observed.status, observed.record, size);
  }
  if (observed.status == SignalEpochGateStatus::ResetRequired) {
    saturatingIncrement(counters_.reset_required);
    return result(UnixDatagramSignalReceiveStatus::ResetRequired,
                  decoded.status, observed.status, observed.record, size);
  }
  saturatingIncrement(counters_.continuity_rejections);
  return result(UnixDatagramSignalReceiveStatus::ContinuityRejected,
                decoded.status, observed.status, observed.record, size);
}

UnixDatagramSignalReceiveResult UnixDatagramSignalReceiver::acknowledgeReset(
    const std::uint64_t output_epoch) noexcept {
  last_error_ = 0;
  const SignalEpochGateResult acknowledged =
      epoch_gate_.acknowledgeReset(output_epoch);
  if (acknowledged.accepted()) {
    saturatingIncrement(counters_.reset_acknowledgements);
    saturatingIncrement(counters_.accepted);
    return result(UnixDatagramSignalReceiveStatus::Accepted,
                  SignalWireCodecStatus::Valid, acknowledged.status,
                  acknowledged.record);
  }
  saturatingIncrement(counters_.reset_acknowledgement_rejections);
  return result(UnixDatagramSignalReceiveStatus::ResetAcknowledgementRejected,
                SignalWireCodecStatus::Valid, acknowledged.status,
                acknowledged.record);
}

bool UnixDatagramSignalReceiver::seedContinuityQuiescent(
    const std::uint64_t output_epoch,
    const std::uint64_t last_publication_sequence,
    const std::uint64_t last_kinetic_sequence) noexcept {
  if (running_ ||
      !epoch_gate_.seedQuiescent(output_epoch, last_publication_sequence,
                                 last_kinetic_sequence)) {
    saturatingIncrement(counters_.invalid_seeds);
    return false;
  }
  kernel_overflow_faulted_ = false;
  kernel_drop_counter_.resetBaseline();
  saturatingIncrement(counters_.quiescent_seeds);
  return true;
}

UnixDatagramSignalReceiveResult UnixDatagramSignalReceiver::result(
    const UnixDatagramSignalReceiveStatus status,
    const SignalWireCodecStatus codec_status,
    const SignalEpochGateStatus epoch_status,
    const PublishedSignalRecord &record, const std::size_t datagram_bytes,
    const std::uint64_t kernel_drop_delta) const noexcept {
  return {status,
          codec_status,
          epoch_status,
          record,
          epoch_gate_.activeEpoch(),
          epoch_gate_.pendingEpoch(),
          datagram_bytes,
          kernel_drop_delta,
          kernel_drop_counter_.total(),
          kernel_drop_telemetry_supported_,
          last_error_};
}

void UnixDatagramSignalReceiver::saturatingIncrement(
    std::uint64_t &value) noexcept {
  if (value != std::numeric_limits<std::uint64_t>::max()) {
    ++value;
  }
}

} // namespace kinetic::signal
