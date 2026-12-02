#include "net/UnixInterpretationControlTransport.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <climits>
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

using core::interpretation::ControlResponseStatus;
using core::interpretation::FrameType;
using core::interpretation::InterpretationControlRequest;
using core::interpretation::InterpretationControlResponse;
using core::interpretation::ProtocolCodec;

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

std::uint64_t now_ns() noexcept {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<
        std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
                                                   .count());
}

std::uint64_t deadline_ns(std::uint32_t timeout_ms) noexcept {
    constexpr std::uint64_t ns_per_ms = 1'000'000;
    const auto now = now_ns();
    const auto duration = static_cast<std::uint64_t>(timeout_ms) * ns_per_ms;
    return now > UINT64_MAX - duration ? UINT64_MAX : now + duration;
}

}  // namespace

UnixInterpretationControlServer::UnixInterpretationControlServer(Config config)
    : config_(std::move(config)) {}

UnixInterpretationControlServer::~UnixInterpretationControlServer() { close(); }

void UnixInterpretationControlServer::set_error(
    UnixControlError code, const char* message) noexcept {
    last_error_code_ = code;
    last_error_ = message;
}

bool UnixInterpretationControlServer::set_nonblocking(int fd) noexcept {
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags == -1 || ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == -1) {
        set_error(UnixControlError::Io, "failed to set non-blocking mode");
        return false;
    }
    return true;
}

bool UnixInterpretationControlServer::open() {
    close();
    last_error_.clear();
    last_error_code_ = UnixControlError::None;
    if (!valid_path(config_.path)) {
        set_error(UnixControlError::InvalidPath,
                  "Unix control socket path is empty or too long");
        return false;
    }
    if (config_.maximum_pending_bytes < ProtocolCodec::frame_header_size ||
        config_.maximum_input_bytes < ProtocolCodec::frame_header_size ||
        config_.maximum_input_bytes > ProtocolCodec::maximum_frame_size) {
        set_error(UnixControlError::Backpressure,
                  "Unix control byte limits are outside the protocol bounds");
        return false;
    }
    try {
        input_.reserve(config_.maximum_input_bytes);
    } catch (const std::bad_alloc&) {
        set_error(UnixControlError::Backpressure,
                  "failed to reserve Unix control input buffer");
        return false;
    }

    listener_fd_ = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (listener_fd_ == -1) {
        set_error(UnixControlError::Socket,
                  "failed to create Unix control socket");
        return false;
    }
    if (!set_nonblocking(listener_fd_)) {
        close();
        return false;
    }
    const auto address = make_address(config_.path);
    if (::bind(listener_fd_, reinterpret_cast<const sockaddr*>(&address),
               sizeof(address)) != 0) {
        set_error(UnixControlError::Bind,
                  "failed to bind Unix control socket path");
        close();
        return false;
    }
    owns_socket_path_ = true;
    if (::chmod(config_.path.c_str(), static_cast<mode_t>(config_.socket_mode)) != 0) {
        set_error(UnixControlError::Permission,
                  "failed to apply Unix control socket permissions");
        close();
        return false;
    }
    if (::listen(listener_fd_, 1) != 0) {
        set_error(UnixControlError::Listen,
                  "failed to listen on Unix control socket");
        close();
        return false;
    }
    return true;
}

bool UnixInterpretationControlServer::accept_client() noexcept {
    if (listener_fd_ == -1 || client_fd_ != -1) return true;
    const int accepted = ::accept(listener_fd_, nullptr, nullptr);
    if (accepted == -1) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return true;
        set_error(UnixControlError::Accept,
                  "failed to accept Unix control client");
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

void UnixInterpretationControlServer::close_client() noexcept {
    if (client_fd_ != -1) {
        ::close(client_fd_);
        client_fd_ = -1;
        ++stats_.clients_closed;
    }
    input_.clear();
    pending_.clear();
    pending_bytes_ = 0;
}

bool UnixInterpretationControlServer::flush_client() noexcept {
    while (client_fd_ != -1 && !pending_.empty()) {
        auto& frame = pending_.front();
        const auto remaining = frame.bytes.size() - frame.offset;
        const auto sent = ::send(client_fd_, frame.bytes.data() + frame.offset,
                                 remaining, send_flags());
        if (sent > 0) {
            frame.offset += static_cast<std::size_t>(sent);
            pending_bytes_ -= static_cast<std::size_t>(sent);
            if (frame.offset == frame.bytes.size()) {
                ++stats_.responses_sent;
                pending_.pop_front();
            }
            continue;
        }
        if (sent == -1 && (errno == EAGAIN || errno == EWOULDBLOCK ||
                           errno == EINTR))
            return true;
        set_error(UnixControlError::Io, "Unix control response write failed");
        close_client();
        return false;
    }
    return true;
}

bool UnixInterpretationControlServer::read_client(const Handler& handler) noexcept {
    std::array<std::uint8_t, 16u * 1024u> bytes{};
    const auto received = ::recv(client_fd_, bytes.data(), bytes.size(), MSG_DONTWAIT);
    if (received == 0) {
        set_error(UnixControlError::PeerClosed, "Unix control client disconnected");
        close_client();
        return true;
    }
    if (received < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return true;
        set_error(UnixControlError::Io, "Unix control request read failed");
        close_client();
        return true;
    }
    if (input_.size() + static_cast<std::size_t>(received) >
        config_.maximum_input_bytes) {
        ++stats_.malformed_requests;
        set_error(UnixControlError::InvalidRequest,
                  "Unix control input exceeds configured bound");
        close_client();
        return true;
    }
    try {
        input_.insert(input_.end(), bytes.begin(),
                      bytes.begin() + static_cast<std::ptrdiff_t>(received));
    } catch (const std::bad_alloc&) {
        ++stats_.malformed_requests;
        set_error(UnixControlError::Backpressure,
                  "Unix control input allocation failed");
        close_client();
        return true;
    }

    constexpr std::size_t maximum_requests_per_service = 64;
    std::size_t handled = 0;
    while (!input_.empty() && handled < maximum_requests_per_service) {
        const auto decoded = ProtocolCodec::decode_one(input_);
        if (!decoded) {
            if (decoded.error == core::interpretation::DecodeError::Truncated)
                break;
            ++stats_.malformed_requests;
            set_error(UnixControlError::InvalidRequest,
                      "malformed Unix control request");
            close_client();
            return true;
        }
        if (decoded.type != FrameType::ControlRequest ||
            !decoded.payload ||
            !std::holds_alternative<InterpretationControlRequest>(*decoded.payload)) {
            ++stats_.malformed_requests;
            set_error(UnixControlError::InvalidRequest,
                      "Unix control endpoint received a non-request frame");
            close_client();
            return true;
        }
        const auto& request = std::get<InterpretationControlRequest>(*decoded.payload);
        std::optional<InterpretationControlResponse> response;
        try {
            response = handler ? handler(request) : std::nullopt;
        } catch (...) {
            ++stats_.handler_failures;
            set_error(UnixControlError::Handler,
                      "Unix control request handler threw");
            close_client();
            return true;
        }
        if (!response) {
            ++stats_.handler_failures;
            set_error(UnixControlError::Handler,
                      "Unix control request handler returned no response");
            close_client();
            return true;
        }
        if (response->request_id != request.request_id) {
            ++stats_.handler_failures;
            set_error(UnixControlError::InvalidResponse,
                      "Unix control response correlation id mismatch");
            close_client();
            return true;
        }
        const auto encoded = ProtocolCodec::encode_control_response(*response);
        if (!encoded) {
            ++stats_.handler_failures;
            set_error(UnixControlError::InvalidResponse,
                      "Unix control response failed protocol validation");
            close_client();
            return true;
        }
        if (encoded->size() > config_.maximum_pending_bytes - pending_bytes_) {
            ++stats_.backpressure_disconnects;
            set_error(UnixControlError::Backpressure,
                      "Unix control response queue is full");
            close_client();
            return true;
        }
        try {
            pending_.push_back({std::move(*encoded), 0});
        } catch (const std::bad_alloc&) {
            ++stats_.backpressure_disconnects;
            set_error(UnixControlError::Backpressure,
                      "Unix control response allocation failed");
            close_client();
            return true;
        }
        pending_bytes_ += pending_.back().bytes.size();
        ++stats_.requests_received;
        ++stats_.responses_queued;
        input_.erase(input_.begin(),
                     input_.begin() + static_cast<std::ptrdiff_t>(decoded.consumed));
        ++handled;
    }
    return flush_client();
}

bool UnixInterpretationControlServer::service(const Handler& handler) {
    if (listener_fd_ == -1) {
        set_error(UnixControlError::Closed, "Unix control server is not open");
        return false;
    }
    std::array<pollfd, 2> descriptors{};
    std::size_t count = 1;
    descriptors[0] = {listener_fd_,
                      static_cast<short>(client_fd_ == -1 ? POLLIN : 0), 0};
    if (client_fd_ != -1) {
        descriptors[1] = {client_fd_,
                          static_cast<short>(POLLIN |
                                             (pending_.empty() ? 0 : POLLOUT)),
                          0};
        count = 2;
    }
    const int ready = ::poll(descriptors.data(), static_cast<nfds_t>(count), 0);
    if (ready == -1) {
        if (errno == EINTR) return true;
        set_error(UnixControlError::Io, "Unix control poll failed");
        return false;
    }
    if ((descriptors[0].revents & POLLIN) && !accept_client()) return false;
    if (client_fd_ == -1) return true;
    const auto events = descriptors[1].revents;
    if (events & (POLLERR | POLLNVAL | POLLHUP)) {
        set_error(UnixControlError::PeerClosed, "Unix control client disconnected");
        close_client();
        return true;
    }
    if (events & POLLIN && !read_client(handler)) return false;
    if (client_fd_ != -1 && (events & POLLOUT) && !flush_client()) return false;
    return true;
}

void UnixInterpretationControlServer::close() noexcept {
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

UnixInterpretationControlClient::UnixInterpretationControlClient(Config config)
    : config_(std::move(config)) {}

UnixInterpretationControlClient::~UnixInterpretationControlClient() { close(); }

void UnixInterpretationControlClient::set_error(
    UnixControlError code, const char* message) noexcept {
    last_error_code_ = code;
    last_error_ = message;
}

bool UnixInterpretationControlClient::set_nonblocking(int fd) noexcept {
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags == -1 || ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == -1) {
        set_error(UnixControlError::Io, "failed to set non-blocking mode");
        return false;
    }
    return true;
}

bool UnixInterpretationControlClient::connect() {
    close();
    last_error_.clear();
    last_error_code_ = UnixControlError::None;
    if (!valid_path(config_.path)) {
        set_error(UnixControlError::InvalidPath,
                  "Unix control socket path is empty or too long");
        return false;
    }
    if (config_.maximum_response_bytes < ProtocolCodec::frame_header_size ||
        config_.maximum_response_bytes > ProtocolCodec::maximum_frame_size) {
        set_error(UnixControlError::Backpressure,
                  "Unix control response limit is outside protocol bounds");
        return false;
    }
    fd_ = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd_ == -1) {
        set_error(UnixControlError::Socket,
                  "failed to create Unix control client socket");
        return false;
    }
    const auto address = make_address(config_.path);
    if (::connect(fd_, reinterpret_cast<const sockaddr*>(&address),
                  sizeof(address)) != 0) {
        set_error(UnixControlError::Connect,
                  "failed to connect Unix control client");
        close();
        return false;
    }
    if (!set_nonblocking(fd_)) {
        close();
        return false;
    }
    input_.clear();
    return true;
}

bool UnixInterpretationControlClient::wait(short events,
                                           std::uint64_t deadline) noexcept {
    if (fd_ == -1) return false;
    const auto now = now_ns();
    if (now >= deadline) {
        set_error(UnixControlError::Timeout, "Unix control request timed out");
        return false;
    }
    const auto remaining_ms = (deadline - now + 999'999) / 1'000'000;
    const auto timeout = static_cast<int>(std::min<std::uint64_t>(
        remaining_ms, static_cast<std::uint64_t>(INT_MAX)));
    pollfd descriptor{fd_, events, 0};
    const int ready = ::poll(&descriptor, 1, timeout);
    if (ready == 0) {
        set_error(UnixControlError::Timeout, "Unix control request timed out");
        return false;
    }
    if (ready == -1) {
        if (errno == EINTR) return wait(events, deadline);
        set_error(UnixControlError::Io, "Unix control poll failed");
        return false;
    }
    if (descriptor.revents & (POLLERR | POLLNVAL | POLLHUP)) {
        set_error(UnixControlError::PeerClosed, "Unix control server disconnected");
        return false;
    }
    return (descriptor.revents & events) != 0;
}

std::optional<InterpretationControlResponse>
UnixInterpretationControlClient::request(
    const InterpretationControlRequest& request, std::uint32_t timeout_ms) {
    if (fd_ == -1) {
        set_error(UnixControlError::Closed, "Unix control client is not connected");
        return std::nullopt;
    }
    const auto encoded = ProtocolCodec::encode_control_request(request);
    if (!encoded) {
        set_error(UnixControlError::InvalidRequest,
                  "Unix control request failed protocol validation");
        return std::nullopt;
    }
    const auto deadline = deadline_ns(timeout_ms);
    std::size_t offset = 0;
    while (offset < encoded->size()) {
        if (!wait(POLLOUT, deadline)) {
            close();
            return std::nullopt;
        }
        const auto sent = ::send(fd_, encoded->data() + offset,
                                 encoded->size() - offset, send_flags());
        if (sent > 0) {
            offset += static_cast<std::size_t>(sent);
            continue;
        }
        if (sent == -1 && (errno == EAGAIN || errno == EWOULDBLOCK ||
                           errno == EINTR))
            continue;
        set_error(UnixControlError::Io, "Unix control request write failed");
        close();
        return std::nullopt;
    }

    std::array<std::uint8_t, 16u * 1024u> bytes{};
    for (;;) {
        if (!wait(POLLIN, deadline)) {
            close();
            return std::nullopt;
        }
        const auto received = ::recv(fd_, bytes.data(), bytes.size(), MSG_DONTWAIT);
        if (received == 0) {
            set_error(UnixControlError::PeerClosed,
                      "Unix control server disconnected");
            close();
            return std::nullopt;
        }
        if (received < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
                continue;
            set_error(UnixControlError::Io, "Unix control response read failed");
            close();
            return std::nullopt;
        }
        if (input_.size() + static_cast<std::size_t>(received) >
            config_.maximum_response_bytes) {
            set_error(UnixControlError::InvalidResponse,
                      "Unix control response exceeds configured bound");
            close();
            return std::nullopt;
        }
        input_.insert(input_.end(), bytes.begin(),
                      bytes.begin() + static_cast<std::ptrdiff_t>(received));
        const auto decoded = ProtocolCodec::decode_one(input_);
        if (!decoded) {
            if (decoded.error == core::interpretation::DecodeError::Truncated)
                continue;
            set_error(UnixControlError::InvalidResponse,
                      "malformed Unix control response");
            close();
            return std::nullopt;
        }
        if (decoded.type != FrameType::ControlResponse || !decoded.payload ||
            !std::holds_alternative<InterpretationControlResponse>(*decoded.payload)) {
            set_error(UnixControlError::InvalidResponse,
                      "Unix control response has the wrong frame type");
            close();
            return std::nullopt;
        }
        const auto response = std::get<InterpretationControlResponse>(*decoded.payload);
        if (response.request_id != request.request_id) {
            set_error(UnixControlError::InvalidResponse,
                      "Unix control response correlation id mismatch");
            close();
            return std::nullopt;
        }
        input_.erase(input_.begin(),
                     input_.begin() + static_cast<std::ptrdiff_t>(decoded.consumed));
        return response;
    }
}

void UnixInterpretationControlClient::close() noexcept {
    if (fd_ != -1) {
        ::close(fd_);
        fd_ = -1;
    }
    input_.clear();
}

}  // namespace net
