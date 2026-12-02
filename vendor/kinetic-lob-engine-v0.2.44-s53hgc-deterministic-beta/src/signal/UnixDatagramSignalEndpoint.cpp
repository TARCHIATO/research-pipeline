#include "kinetic/signal/UnixDatagramSignalEndpoint.h"

#include <cerrno>
#include <fcntl.h>
#include <limits>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace kinetic::signal {

namespace {

bool configureDescriptor(const int descriptor) noexcept {
  int socket_type = 0;
  socklen_t socket_type_size = sizeof(socket_type);
  if (::getsockopt(descriptor, SOL_SOCKET, SO_TYPE, &socket_type,
                   &socket_type_size) != 0 ||
      socket_type != SOCK_DGRAM) {
    return false;
  }
  sockaddr_storage peer{};
  socklen_t peer_size = sizeof(peer);
  if (::getpeername(descriptor, reinterpret_cast<sockaddr *>(&peer),
                    &peer_size) != 0 ||
      peer.ss_family != AF_UNIX) {
    return false;
  }
  const int status_flags = ::fcntl(descriptor, F_GETFL, 0);
  if (status_flags < 0 ||
      ::fcntl(descriptor, F_SETFL, status_flags | O_NONBLOCK) != 0) {
    return false;
  }
  const int descriptor_flags = ::fcntl(descriptor, F_GETFD, 0);
  if (descriptor_flags < 0 ||
      ::fcntl(descriptor, F_SETFD, descriptor_flags | FD_CLOEXEC) != 0) {
    return false;
  }
#ifdef SO_NOSIGPIPE
  const int enabled = 1;
  if (::setsockopt(descriptor, SOL_SOCKET, SO_NOSIGPIPE, &enabled,
                   sizeof(enabled)) != 0) {
    return false;
  }
#endif
  return true;
}

bool isBackpressureError(const int error) noexcept {
  return error == EAGAIN || error == EWOULDBLOCK || error == ENOBUFS ||
         error == EINTR;
}

bool isClosedError(const int error) noexcept {
  return error == EPIPE || error == ECONNRESET || error == ECONNREFUSED ||
         error == ENOTCONN || error == EDESTADDRREQ;
}

} // namespace

UnixDatagramSignalEndpoint::~UnixDatagramSignalEndpoint() noexcept {
  if (descriptor_ >= 0) {
    (void)::close(descriptor_);
  }
}

bool UnixDatagramSignalEndpoint::replaceDescriptorQuiescent(
    const int source_descriptor) noexcept {
  const std::uint64_t target_generation =
      generation_ == std::numeric_limits<std::uint64_t>::max()
          ? 0U
          : generation_ + 1U;
  return replaceDescriptorQuiescentAtGeneration(source_descriptor,
                                                target_generation);
}

bool UnixDatagramSignalEndpoint::replaceDescriptorQuiescentAtGeneration(
    const int source_descriptor,
    const std::uint64_t target_generation) noexcept {
  saturatingIncrement(counters_.descriptor_replacement_attempts);
  if (running_ || source_descriptor < 0 || target_generation == 0U ||
      target_generation <= generation_) {
    saturatingIncrement(counters_.invalid_descriptors);
    return false;
  }
  const int duplicated = ::dup(source_descriptor);
  if (duplicated < 0 || !configureDescriptor(duplicated)) {
    if (duplicated >= 0) {
      (void)::close(duplicated);
    }
    saturatingIncrement(counters_.invalid_descriptors);
    return false;
  }
  if (descriptor_ >= 0) {
    (void)::close(descriptor_);
  }
  descriptor_ = duplicated;
  generation_ = target_generation;
  running_ = false;
  last_error_ = 0;
  saturatingIncrement(counters_.descriptor_replacements);
  return true;
}

bool UnixDatagramSignalEndpoint::closeQuiescent() noexcept {
  if (running_) {
    return false;
  }
  if (descriptor_ >= 0) {
    (void)::close(descriptor_);
  }
  descriptor_ = -1;
  last_error_ = 0;
  faulted_ = false;
  return true;
}

SignalTransportEndpoint UnixDatagramSignalEndpoint::endpoint() noexcept {
  return {this, startCallback, sendCallback, stopCallback, recoverCallback};
}

bool UnixDatagramSignalEndpoint::startCallback(void *context) noexcept {
  return static_cast<UnixDatagramSignalEndpoint *>(context)->startImpl();
}

SignalTransportSendStatus UnixDatagramSignalEndpoint::sendCallback(
    void *context, const SignalWireFrame &frame) noexcept {
  return static_cast<UnixDatagramSignalEndpoint *>(context)->sendImpl(frame);
}

bool UnixDatagramSignalEndpoint::stopCallback(void *context) noexcept {
  return static_cast<UnixDatagramSignalEndpoint *>(context)->stopImpl();
}

bool UnixDatagramSignalEndpoint::recoverCallback(void *context) noexcept {
  return static_cast<UnixDatagramSignalEndpoint *>(context)->recoverImpl();
}

bool UnixDatagramSignalEndpoint::startImpl() noexcept {
  if (descriptor_ < 0 || running_ || faulted_) {
    saturatingIncrement(counters_.start_rejections);
    return false;
  }
  running_ = true;
  last_error_ = 0;
  saturatingIncrement(counters_.starts);
  return true;
}

SignalTransportSendStatus
UnixDatagramSignalEndpoint::sendImpl(const SignalWireFrame &frame) noexcept {
  saturatingIncrement(counters_.send_attempts);
  if (!running_ || descriptor_ < 0) {
    last_error_ = ENOTCONN;
    running_ = false;
    saturatingIncrement(counters_.closed);
    return SignalTransportSendStatus::Closed;
  }
  int flags = MSG_DONTWAIT;
#ifdef MSG_NOSIGNAL
  flags |= MSG_NOSIGNAL;
#endif
  const ssize_t sent = ::send(descriptor_, frame.data(), frame.size(), flags);
  if (sent == static_cast<ssize_t>(frame.size())) {
    saturatingIncrement(counters_.sent);
    return SignalTransportSendStatus::Sent;
  }
  if (sent >= 0) {
    latchFault(EMSGSIZE);
    return SignalTransportSendStatus::Faulted;
  }
  const int error = errno;
  last_error_ = error;
  if (isBackpressureError(error)) {
    saturatingIncrement(counters_.backpressure);
    return SignalTransportSendStatus::Backpressure;
  }
  if (isClosedError(error)) {
    running_ = false;
    saturatingIncrement(counters_.closed);
    return SignalTransportSendStatus::Closed;
  }
  latchFault(error);
  return SignalTransportSendStatus::Faulted;
}

bool UnixDatagramSignalEndpoint::stopImpl() noexcept {
  running_ = false;
  saturatingIncrement(counters_.stops);
  return true;
}

bool UnixDatagramSignalEndpoint::recoverImpl() noexcept {
  if (running_ || descriptor_ < 0 ||
      (faulted_ && generation_ <= fault_generation_)) {
    saturatingIncrement(counters_.recovery_rejections);
    return false;
  }
  faulted_ = false;
  last_error_ = 0;
  saturatingIncrement(counters_.recoveries);
  return true;
}

void UnixDatagramSignalEndpoint::latchFault(const int error) noexcept {
  running_ = false;
  faulted_ = true;
  fault_generation_ = generation_;
  last_error_ = error;
  saturatingIncrement(counters_.faults);
}

void UnixDatagramSignalEndpoint::saturatingIncrement(
    std::uint64_t &value) noexcept {
  if (value != std::numeric_limits<std::uint64_t>::max()) {
    ++value;
  }
}

} // namespace kinetic::signal
