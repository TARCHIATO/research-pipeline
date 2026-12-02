#include "net/UnixInterpretationTransport.h"

#include <array>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <new>
#include <utility>

namespace net {
namespace {

bool valid_path(const std::string& path) noexcept {
    return !path.empty() && path.size() < sizeof(sockaddr_un{}.sun_path);
}

sockaddr_un make_address(const std::string& path) noexcept {
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    std::memcpy(address.sun_path, path.data(), path.size());
    address.sun_path[path.size()] = '\0';
    return address;
}

int send_flags() noexcept {
#ifdef MSG_NOSIGNAL
    return MSG_DONTWAIT | MSG_NOSIGNAL;
#else
    return MSG_DONTWAIT;
#endif
}

}  // namespace

UnixInterpretationPublisher::UnixInterpretationPublisher(Config config)
    : config_(std::move(config)) {}

UnixInterpretationPublisher::~UnixInterpretationPublisher() { close(); }

void UnixInterpretationPublisher::set_error(
    UnixTransportError code, const char* message) noexcept {
    last_error_code_ = code;
    last_error_ = message;
}

bool UnixInterpretationPublisher::set_nonblocking(int fd) noexcept {
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags == -1 || ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == -1) {
        set_error(UnixTransportError::Io, "failed to set non-blocking mode");
        return false;
    }
    return true;
}

bool UnixInterpretationPublisher::open() {
    close();
    last_error_.clear();
    last_error_code_ = UnixTransportError::None;
    if (!valid_path(config_.path)) {
        set_error(UnixTransportError::InvalidPath,
                  "Unix socket path is empty or too long");
        return false;
    }
    if (config_.maximum_pending_bytes <
        core::interpretation::ProtocolCodec::frame_header_size) {
        set_error(UnixTransportError::Backpressure,
                  "pending queue limit is smaller than a frame header");
        return false;
    }

    listener_fd_ = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (listener_fd_ == -1) {
        set_error(UnixTransportError::Socket, "failed to create Unix socket");
        return false;
    }
    if (!set_nonblocking(listener_fd_)) {
        close();
        return false;
    }
    const auto address = make_address(config_.path);
    if (::bind(listener_fd_, reinterpret_cast<const sockaddr*>(&address),
               sizeof(address)) != 0) {
        set_error(UnixTransportError::Bind,
                  "failed to bind Unix socket path");
        close();
        return false;
    }
    owns_socket_path_ = true;
    if (::chmod(config_.path.c_str(), static_cast<mode_t>(config_.socket_mode)) != 0) {
        set_error(UnixTransportError::Permission,
                  "failed to apply Unix socket permissions");
        close();
        return false;
    }
    if (::listen(listener_fd_, 1) != 0) {
        set_error(UnixTransportError::Listen,
                  "failed to listen on Unix socket");
        close();
        return false;
    }
    return true;
}

bool UnixInterpretationPublisher::accept_client() noexcept {
    if (listener_fd_ == -1 || client_fd_ != -1) return true;
    const int accepted = ::accept(listener_fd_, nullptr, nullptr);
    if (accepted == -1) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return true;
        set_error(UnixTransportError::Accept, "failed to accept Unix client");
        return false;
    }
    if (!set_nonblocking(accepted)) {
        ::close(accepted);
        return false;
    }
    client_fd_ = accepted;
    ++stats_.clients_accepted;
    return true;
}

void UnixInterpretationPublisher::close_client() noexcept {
    if (client_fd_ != -1) {
        ::close(client_fd_);
        client_fd_ = -1;
        ++stats_.clients_closed;
    }
    pending_.clear();
    pending_bytes_ = 0;
}

bool UnixInterpretationPublisher::flush_client() noexcept {
    while (client_fd_ != -1 && !pending_.empty()) {
        auto& frame = pending_.front();
        const auto remaining = frame.bytes.size() - frame.offset;
        const auto sent = ::send(client_fd_, frame.bytes.data() + frame.offset,
                                 remaining, send_flags());
        if (sent > 0) {
            frame.offset += static_cast<std::size_t>(sent);
            pending_bytes_ -= static_cast<std::size_t>(sent);
            stats_.bytes_sent += static_cast<std::uint64_t>(sent);
            if (frame.offset == frame.bytes.size()) {
                ++stats_.frames_sent;
                pending_.pop_front();
            }
            continue;
        }
        if (sent == -1 && (errno == EAGAIN || errno == EWOULDBLOCK ||
                           errno == EINTR)) {
            return true;
        }
        set_error(UnixTransportError::Io, "Unix client write failed");
        close_client();
        return false;
    }
    return true;
}

bool UnixInterpretationPublisher::service() {
    if (listener_fd_ == -1) {
        set_error(UnixTransportError::Closed, "Unix publisher is not open");
        return false;
    }

    std::array<pollfd, 2> descriptors{};
    std::size_t count = 1;
    descriptors[0] = {listener_fd_,
                      static_cast<short>(client_fd_ == -1 ? POLLIN : 0), 0};
    if (client_fd_ != -1) {
        descriptors[1] = {client_fd_, static_cast<short>(POLLIN | POLLOUT), 0};
        count = 2;
    }
    const int ready = ::poll(descriptors.data(), static_cast<nfds_t>(count), 0);
    if (ready == -1) {
        if (errno == EINTR) return true;
        set_error(UnixTransportError::Io, "Unix publisher poll failed");
        return false;
    }
    if ((descriptors[0].revents & POLLIN) && !accept_client()) return false;
    if (client_fd_ == -1) return true;

    const auto events = descriptors[1].revents;
    if (events & (POLLERR | POLLNVAL | POLLHUP)) {
        set_error(UnixTransportError::PeerClosed, "Unix client disconnected");
        close_client();
        return true;
    }
    if (events & POLLIN) {
        char byte = 0;
        const auto received = ::recv(client_fd_, &byte, sizeof(byte), MSG_DONTWAIT);
        if (received == 0) {
            set_error(UnixTransportError::PeerClosed, "Unix client disconnected");
            close_client();
            return true;
        }
        if (received > 0) {
            set_error(UnixTransportError::Io,
                      "Unix interpretation transport is publish-only");
            close_client();
            return true;
        }
        if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
            set_error(UnixTransportError::Io, "Unix client read failed");
            close_client();
            return true;
        }
    }
    if (client_fd_ != -1 && (events & POLLOUT)) (void)flush_client();
    return true;
}

bool UnixInterpretationPublisher::publish(
    std::span<const std::uint8_t> frame) {
    const auto decoded = core::interpretation::ProtocolCodec::decode_one(frame);
    if (!decoded || decoded.consumed != frame.size()) {
        set_error(UnixTransportError::InvalidFrame,
                  "publisher accepts exactly one valid protocol frame");
        return false;
    }
    if (client_fd_ == -1) {
        ++stats_.no_client_drops;
        set_error(UnixTransportError::NoClient, "no Unix interpretation client connected");
        return false;
    }
    if (frame.size() > config_.maximum_pending_bytes - pending_bytes_) {
        ++stats_.backpressure_disconnects;
        set_error(UnixTransportError::Backpressure,
                  "Unix interpretation client queue is full");
        close_client();
        return false;
    }
    try {
        pending_.push_back({std::vector<std::uint8_t>(frame.begin(), frame.end()), 0});
    } catch (const std::bad_alloc&) {
        ++stats_.backpressure_disconnects;
        set_error(UnixTransportError::Backpressure,
                  "Unix interpretation queue allocation failed");
        close_client();
        return false;
    }
    pending_bytes_ += frame.size();
    ++stats_.frames_queued;
    return flush_client();
}

void UnixInterpretationPublisher::close() noexcept {
    close_client();
    if (listener_fd_ != -1) {
        ::close(listener_fd_);
        listener_fd_ = -1;
    }
    if (owns_socket_path_) {
        (void)::unlink(config_.path.c_str());
        owns_socket_path_ = false;
    }
}

UnixInterpretationClient::UnixInterpretationClient(Config config)
    : config_(std::move(config)), decoder_(config_.decoder) {}

UnixInterpretationClient::~UnixInterpretationClient() { close(); }

void UnixInterpretationClient::set_error(
    UnixTransportError code, const char* message) noexcept {
    last_error_code_ = code;
    last_error_ = message;
}

bool UnixInterpretationClient::set_nonblocking(int fd) noexcept {
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags == -1 || ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == -1) {
        set_error(UnixTransportError::Io, "failed to set non-blocking mode");
        return false;
    }
    return true;
}

bool UnixInterpretationClient::connect() {
    close();
    last_error_.clear();
    last_error_code_ = UnixTransportError::None;
    if (!valid_path(config_.path)) {
        set_error(UnixTransportError::InvalidPath,
                  "Unix socket path is empty or too long");
        return false;
    }
    fd_ = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd_ == -1) {
        set_error(UnixTransportError::Socket, "failed to create Unix client socket");
        return false;
    }
    const auto address = make_address(config_.path);
    if (::connect(fd_, reinterpret_cast<const sockaddr*>(&address),
                  sizeof(address)) != 0) {
        set_error(UnixTransportError::Connect, "failed to connect Unix client");
        close();
        return false;
    }
    if (!set_nonblocking(fd_)) {
        close();
        return false;
    }
    decoder_.reset();
    return true;
}

core::interpretation::StreamConsumeResult UnixInterpretationClient::poll(
    std::uint32_t timeout_ms) {
    core::interpretation::StreamConsumeResult result{};
    if (fd_ == -1) {
        result.error = core::interpretation::StreamError::Closed;
        result.fatal = true;
        return result;
    }
    pollfd descriptor{fd_, POLLIN, 0};
    const int ready = ::poll(&descriptor, 1, static_cast<int>(timeout_ms));
    if (ready == -1) {
        if (errno == EINTR) return result;
        set_error(UnixTransportError::Io, "Unix client poll failed");
        close();
        result.error = core::interpretation::StreamError::Closed;
        result.fatal = true;
        return result;
    }
    if (ready == 0) {
        result.bytes_buffered = decoder_.buffered_bytes();
        result.resync_required = decoder_.consumer().status().state ==
                                 core::interpretation::ConsumerState::ResyncRequired;
        return result;
    }
    std::array<std::uint8_t, 64u * 1024u> bytes{};
    const auto received = ::recv(fd_, bytes.data(), bytes.size(), MSG_DONTWAIT);
    if (received == 0) {
        set_error(UnixTransportError::PeerClosed, "Unix publisher disconnected");
        close();
        result.error = core::interpretation::StreamError::Closed;
        result.fatal = true;
        return result;
    }
    if (received < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return result;
        set_error(UnixTransportError::Io, "Unix client read failed");
        close();
        result.error = core::interpretation::StreamError::Closed;
        result.fatal = true;
        return result;
    }
    result = decoder_.push({bytes.data(), static_cast<std::size_t>(received)});
    if (result.fatal) {
        set_error(UnixTransportError::InvalidFrame,
                  "Unix interpretation stream failed closed");
        close();
    }
    return result;
}

void UnixInterpretationClient::close() noexcept {
    if (fd_ != -1) {
        ::close(fd_);
        fd_ = -1;
    }
}

}  // namespace net
