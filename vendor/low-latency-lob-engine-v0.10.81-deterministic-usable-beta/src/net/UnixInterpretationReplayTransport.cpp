#include "net/UnixInterpretationReplayTransport.h"

#include "core/InterpretationReplayValidator.h"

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

using core::interpretation::ControlRequestKind;
using core::interpretation::ControlResponseStatus;
using core::interpretation::DecodeError;
using core::interpretation::FrameType;
using core::interpretation::InterpretationControlRequest;
using core::interpretation::InterpretationControlResponse;
using core::interpretation::ProtocolCodec;
using core::interpretation::ReplayHistoryError;
using core::interpretation::ReplayUnavailableReason;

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

std::uint64_t make_deadline(std::uint32_t timeout_ms) noexcept {
    constexpr std::uint64_t ns_per_ms = 1'000'000;
    const auto now = now_ns();
    const auto duration = static_cast<std::uint64_t>(timeout_ms) * ns_per_ms;
    return now > UINT64_MAX - duration ? UINT64_MAX : now + duration;
}

bool size_add_overflows(std::size_t left, std::size_t right) noexcept {
    return left > static_cast<std::size_t>(-1) - right;
}

ReplayUnavailableReason replay_reason(ReplayHistoryError error) noexcept {
    switch (error) {
    case ReplayHistoryError::Disabled:
        return ReplayUnavailableReason::Disabled;
    case ReplayHistoryError::Empty:
        return ReplayUnavailableReason::Empty;
    case ReplayHistoryError::BeforeWindow:
        return ReplayUnavailableReason::BeforeWindow;
    case ReplayHistoryError::AheadOfWindow:
        return ReplayUnavailableReason::AheadOfWindow;
    case ReplayHistoryError::AllocationFailure:
        return ReplayUnavailableReason::ResourceLimit;
    case ReplayHistoryError::InvalidFrame:
    case ReplayHistoryError::None:
        return ReplayUnavailableReason::InvalidHistory;
    }
    return ReplayUnavailableReason::InvalidHistory;
}

}  // namespace

UnixInterpretationReplayServer::UnixInterpretationReplayServer(Config config)
    : config_(std::move(config)) {}

UnixInterpretationReplayServer::~UnixInterpretationReplayServer() { close(); }

void UnixInterpretationReplayServer::set_error(
    UnixReplayError code, const char* message) noexcept {
    last_error_code_ = code;
    last_error_ = message;
}

bool UnixInterpretationReplayServer::set_nonblocking(int fd) noexcept {
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags == -1 || ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == -1) {
        set_error(UnixReplayError::Io, "failed to set non-blocking replay mode");
        return false;
    }
    return true;
}

bool UnixInterpretationReplayServer::open() {
    close();
    last_error_.clear();
    last_error_code_ = UnixReplayError::None;
    if (!valid_path(config_.path)) {
        set_error(UnixReplayError::InvalidPath,
                  "Unix replay socket path is empty or too long");
        return false;
    }
    if (config_.maximum_pending_bytes < ProtocolCodec::frame_header_size ||
        config_.maximum_input_bytes < ProtocolCodec::frame_header_size ||
        config_.maximum_input_bytes > ProtocolCodec::maximum_frame_size) {
        set_error(UnixReplayError::Backpressure,
                  "Unix replay byte limits are outside protocol bounds");
        return false;
    }
    try {
        input_.reserve(config_.maximum_input_bytes);
    } catch (const std::bad_alloc&) {
        set_error(UnixReplayError::Backpressure,
                  "failed to reserve Unix replay input buffer");
        return false;
    }
    listener_fd_ = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (listener_fd_ == -1) {
        set_error(UnixReplayError::Socket, "failed to create Unix replay socket");
        return false;
    }
    if (!set_nonblocking(listener_fd_)) {
        close();
        return false;
    }
    const auto address = make_address(config_.path);
    if (::bind(listener_fd_, reinterpret_cast<const sockaddr*>(&address),
               sizeof(address)) != 0) {
        set_error(UnixReplayError::Bind, "failed to bind Unix replay socket path");
        close();
        return false;
    }
    owns_socket_path_ = true;
    if (::chmod(config_.path.c_str(), static_cast<mode_t>(config_.socket_mode)) != 0) {
        set_error(UnixReplayError::Permission,
                  "failed to apply Unix replay socket permissions");
        close();
        return false;
    }
    if (::listen(listener_fd_, 1) != 0) {
        set_error(UnixReplayError::Listen, "failed to listen on Unix replay socket");
        close();
        return false;
    }
    return true;
}

bool UnixInterpretationReplayServer::accept_client() noexcept {
    if (listener_fd_ == -1 || client_fd_ != -1) return true;
    const int accepted = ::accept(listener_fd_, nullptr, nullptr);
    if (accepted == -1) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return true;
        set_error(UnixReplayError::Accept, "failed to accept Unix replay client");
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

void UnixInterpretationReplayServer::close_client() noexcept {
    if (client_fd_ != -1) {
        ::close(client_fd_);
        client_fd_ = -1;
        ++stats_.clients_closed;
    }
    close_after_flush_ = false;
    input_.clear();
    pending_.clear();
    pending_bytes_ = 0;
}

bool UnixInterpretationReplayServer::flush_client() noexcept {
    while (client_fd_ != -1 && !pending_.empty()) {
        auto& frame = pending_.front();
        const auto remaining = frame.bytes.size() - frame.offset;
        const auto sent = ::send(client_fd_, frame.bytes.data() + frame.offset,
                                 remaining, send_flags());
        if (sent > 0) {
            frame.offset += static_cast<std::size_t>(sent);
            pending_bytes_ -= static_cast<std::size_t>(sent);
            if (frame.offset == frame.bytes.size()) {
                if (frame.response) ++stats_.responses_sent;
                else ++stats_.frames_sent;
                pending_.pop_front();
            }
            continue;
        }
        if (sent == -1 && (errno == EAGAIN || errno == EWOULDBLOCK ||
                           errno == EINTR)) return true;
        set_error(UnixReplayError::Io, "Unix replay response write failed");
        close_client();
        return false;
    }
    if (client_fd_ != -1 && close_after_flush_ && pending_.empty()) close_client();
    return true;
}

bool UnixInterpretationReplayServer::read_client(const Provider& provider) noexcept {
    std::array<std::uint8_t, 16u * 1024u> bytes{};
    const auto received = ::recv(client_fd_, bytes.data(), bytes.size(), MSG_DONTWAIT);
    if (received == 0) {
        set_error(UnixReplayError::PeerClosed, "Unix replay client disconnected");
        close_client();
        return true;
    }
    if (received < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return true;
        set_error(UnixReplayError::Io, "Unix replay request read failed");
        close_client();
        return true;
    }
    if (input_.size() + static_cast<std::size_t>(received) >
        config_.maximum_input_bytes) {
        ++stats_.malformed_requests;
        set_error(UnixReplayError::Backpressure,
                  "Unix replay input exceeds configured bound");
        close_client();
        return true;
    }
    try {
        input_.insert(input_.end(), bytes.begin(),
                      bytes.begin() + static_cast<std::ptrdiff_t>(received));
    } catch (const std::bad_alloc&) {
        ++stats_.malformed_requests;
        set_error(UnixReplayError::Backpressure,
                  "Unix replay input allocation failed");
        close_client();
        return true;
    }
    const auto decoded = ProtocolCodec::decode_one(input_);
    if (!decoded) {
        if (decoded.error == DecodeError::Truncated) return true;
        ++stats_.malformed_requests;
        set_error(UnixReplayError::InvalidRequest, "malformed Unix replay request");
        close_client();
        return true;
    }
    if (decoded.type != FrameType::ControlRequest || !decoded.payload ||
        !std::holds_alternative<InterpretationControlRequest>(*decoded.payload) ||
        input_.size() != decoded.consumed) {
        ++stats_.malformed_requests;
        set_error(UnixReplayError::InvalidRequest,
                  "Unix replay endpoint accepts one request frame per connection");
        close_client();
        return true;
    }
    const auto& request = std::get<InterpretationControlRequest>(*decoded.payload);
    if (request.kind != ControlRequestKind::RequestReplay) {
        ++stats_.malformed_requests;
        set_error(UnixReplayError::InvalidRequest,
                  "Unix replay endpoint received an unsupported request kind");
        close_client();
        return true;
    }

    core::interpretation::ReplayHistoryRangeResult provided{};
    try {
        provided = provider
            ? provider(request.last_kinetic_sequence)
            : core::interpretation::ReplayHistoryRangeResult{
                  std::nullopt, ReplayHistoryError::Disabled};
    } catch (...) {
        set_error(UnixReplayError::Provider, "Unix replay provider threw");
        close_client();
        return true;
    }
    InterpretationControlResponse response{};
    response.request_id = request.request_id;
    response.acknowledged_kinetic_sequence = request.last_kinetic_sequence;
    auto range = std::move(provided.range);
    if (range && provided.error == ReplayHistoryError::None) {
        response.status = ControlResponseStatus::ReplayAvailable;
        response.server_kinetic_sequence = range->last_sequence;
        if (!range->frames.empty()) {
            response.replay_first_sequence = range->first_sequence;
            response.replay_last_sequence = range->last_sequence;
            response.replay_frame_count = range->frames.size();
        }
    } else {
        range.reset();
        response.status = ControlResponseStatus::ReplayUnavailable;
        response.replay_unavailable_reason = replay_reason(provided.error);
        ++stats_.unavailable_requests;
    }
    auto encoded_response = ProtocolCodec::encode_control_response(response);
    if (!encoded_response) {
        set_error(UnixReplayError::InvalidResponse,
                  "Unix replay response failed protocol validation");
        close_client();
        return true;
    }
    std::size_t total_bytes = encoded_response->size();
    if (range) {
        for (const auto& frame : range->frames) {
            if (frame.size() < ProtocolCodec::frame_header_size ||
                frame.size() > ProtocolCodec::maximum_frame_size ||
                size_add_overflows(total_bytes, frame.size())) {
                set_error(UnixReplayError::Provider,
                          "Unix replay provider returned an invalid frame");
                close_client();
                return true;
            }
            total_bytes += frame.size();
        }
    }
    if (total_bytes > config_.maximum_pending_bytes) {
        if (range) ++stats_.unavailable_requests;
        range.reset();
        response.status = ControlResponseStatus::ReplayUnavailable;
        response.replay_unavailable_reason = ReplayUnavailableReason::ResourceLimit;
        response.server_kinetic_sequence = 0;
        response.replay_first_sequence = 0;
        response.replay_last_sequence = 0;
        response.replay_frame_count = 0;
        encoded_response = ProtocolCodec::encode_control_response(response);
        if (!encoded_response || encoded_response->size() > config_.maximum_pending_bytes) {
            ++stats_.backpressure_disconnects;
            set_error(UnixReplayError::Backpressure,
                      "Unix replay response queue cannot fit its response");
            close_client();
            return true;
        }
        total_bytes = encoded_response->size();
    }
    try {
        pending_.push_back({std::move(*encoded_response), 0, true});
        ++stats_.responses_queued;
        if (range) {
            for (auto& frame : range->frames) {
                pending_.push_back({std::move(frame), 0, false});
                ++stats_.frames_queued;
            }
            ++stats_.batches_served;
        }
    } catch (const std::bad_alloc&) {
        ++stats_.backpressure_disconnects;
        set_error(UnixReplayError::Backpressure,
                  "Unix replay response queue allocation failed");
        close_client();
        return true;
    }
    pending_bytes_ = total_bytes;
    ++stats_.requests_received;
    input_.clear();
    close_after_flush_ = true;
    return flush_client();
}

bool UnixInterpretationReplayServer::service(const Provider& provider) {
    if (listener_fd_ == -1) {
        set_error(UnixReplayError::Closed, "Unix replay server is not open");
        return false;
    }
    std::array<pollfd, 2> descriptors{};
    std::size_t count = 1;
    descriptors[0] = {listener_fd_,
                      static_cast<short>(client_fd_ == -1 ? POLLIN : 0), 0};
    if (client_fd_ != -1) {
        descriptors[1] = {client_fd_, static_cast<short>(
                             POLLIN | (pending_.empty() ? 0 : POLLOUT)), 0};
        count = 2;
    }
    const int ready = ::poll(descriptors.data(), static_cast<nfds_t>(count), 0);
    if (ready == -1) {
        if (errno == EINTR) return true;
        set_error(UnixReplayError::Io, "Unix replay poll failed");
        return false;
    }
    if ((descriptors[0].revents & POLLIN) && !accept_client()) return false;
    if (client_fd_ == -1) return true;
    const auto events = descriptors[1].revents;
    if (events & (POLLERR | POLLNVAL | POLLHUP)) {
        set_error(UnixReplayError::PeerClosed, "Unix replay client disconnected");
        close_client();
        return true;
    }
    if (events & POLLIN && !read_client(provider)) return false;
    if (client_fd_ != -1 && (events & POLLOUT) && !flush_client()) return false;
    return true;
}

void UnixInterpretationReplayServer::close() noexcept {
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

UnixInterpretationReplayClient::UnixInterpretationReplayClient(Config config)
    : config_(std::move(config)) {}

UnixInterpretationReplayClient::~UnixInterpretationReplayClient() { close(); }

void UnixInterpretationReplayClient::set_error(
    UnixReplayError code, const char* message) noexcept {
    last_error_code_ = code;
    last_error_ = message;
}

bool UnixInterpretationReplayClient::set_nonblocking(int fd) noexcept {
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags == -1 || ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == -1) {
        set_error(UnixReplayError::Io,
                  "failed to set non-blocking replay client mode");
        return false;
    }
    return true;
}

bool UnixInterpretationReplayClient::connect() {
    close();
    last_error_.clear();
    last_error_code_ = UnixReplayError::None;
    if (!valid_path(config_.path)) {
        set_error(UnixReplayError::InvalidPath,
                  "Unix replay socket path is empty or too long");
        return false;
    }
    if (config_.maximum_response_bytes < ProtocolCodec::frame_header_size) {
        set_error(UnixReplayError::Backpressure,
                  "Unix replay response limit is below protocol framing");
        return false;
    }
    fd_ = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd_ == -1) {
        set_error(UnixReplayError::Socket,
                  "failed to create Unix replay client socket");
        return false;
    }
    const auto address = make_address(config_.path);
    if (::connect(fd_, reinterpret_cast<const sockaddr*>(&address),
                  sizeof(address)) != 0) {
        set_error(UnixReplayError::Connect,
                  "failed to connect Unix replay client");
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

bool UnixInterpretationReplayClient::wait(short events,
                                          std::uint64_t deadline) noexcept {
    if (fd_ == -1) return false;
    const auto now = now_ns();
    if (now >= deadline) {
        set_error(UnixReplayError::Timeout, "Unix replay request timed out");
        return false;
    }
    const auto remaining_ms = (deadline - now + 999'999) / 1'000'000;
    const auto timeout = static_cast<int>(std::min<std::uint64_t>(
        remaining_ms, static_cast<std::uint64_t>(INT_MAX)));
    pollfd descriptor{fd_, events, 0};
    const int ready = ::poll(&descriptor, 1, timeout);
    if (ready == 0) {
        set_error(UnixReplayError::Timeout, "Unix replay request timed out");
        return false;
    }
    if (ready == -1) {
        if (errno == EINTR) return wait(events, deadline);
        set_error(UnixReplayError::Io, "Unix replay poll failed");
        return false;
    }
    if (descriptor.revents & events) return true;
    if (descriptor.revents & (POLLERR | POLLNVAL | POLLHUP)) {
        set_error(UnixReplayError::PeerClosed, "Unix replay server disconnected");
        return false;
    }
    return false;
}

std::optional<UnixInterpretationReplayResult>
UnixInterpretationReplayClient::request(
    const InterpretationControlRequest& request, std::uint32_t timeout_ms) {
    if (fd_ == -1) {
        set_error(UnixReplayError::Closed, "Unix replay client is not connected");
        return std::nullopt;
    }
    if (request.kind != ControlRequestKind::RequestReplay) {
        set_error(UnixReplayError::InvalidRequest,
                  "Unix replay client requires a replay request");
        return std::nullopt;
    }
    const auto encoded = ProtocolCodec::encode_control_request(request);
    if (!encoded) {
        set_error(UnixReplayError::InvalidRequest,
                  "Unix replay request failed protocol validation");
        return std::nullopt;
    }
    const auto deadline = make_deadline(timeout_ms);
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
                           errno == EINTR)) continue;
        set_error(UnixReplayError::Io, "Unix replay request write failed");
        close();
        return std::nullopt;
    }

    std::array<std::uint8_t, 16u * 1024u> bytes{};
    std::optional<InterpretationControlResponse> response;
    UnixInterpretationReplayResult result{};
    for (;;) {
        while (!input_.empty()) {
            const auto decoded = ProtocolCodec::decode_one(input_);
            if (!decoded) {
                if (decoded.error == DecodeError::Truncated) break;
                set_error(UnixReplayError::InvalidResponse,
                          "malformed Unix replay response");
                close();
                return std::nullopt;
            }
            if (!response) {
                if (decoded.type != FrameType::ControlResponse || !decoded.payload ||
                    !std::holds_alternative<InterpretationControlResponse>(
                        *decoded.payload)) {
                    set_error(UnixReplayError::InvalidResponse,
                              "Unix replay response has the wrong frame type");
                    close();
                    return std::nullopt;
                }
                response = std::get<InterpretationControlResponse>(*decoded.payload);
                if (response->request_id != request.request_id ||
                    (response->status != ControlResponseStatus::ReplayAvailable &&
                     response->status != ControlResponseStatus::ReplayUnavailable)) {
                    set_error(UnixReplayError::InvalidResponse,
                              "Unix replay response correlation or status is invalid");
                    close();
                    return std::nullopt;
                }
                if (response->status == ControlResponseStatus::ReplayUnavailable &&
                    (response->replay_first_sequence != 0 ||
                     response->replay_last_sequence != 0 ||
                     response->replay_frame_count != 0)) {
                    set_error(UnixReplayError::InvalidResponse,
                              "unavailable replay response contains metadata");
                    close();
                    return std::nullopt;
                }
                result.response = *response;
                if (response->replay_frame_count >
                    config_.maximum_response_bytes /
                        ProtocolCodec::frame_header_size) {
                    set_error(UnixReplayError::Backpressure,
                              "Unix replay frame count exceeds client bound");
                    close();
                    return std::nullopt;
                }
            } else {
                if (decoded.type != FrameType::Event || !decoded.payload ||
                    !std::holds_alternative<core::InterpretationEvent>(
                        *decoded.payload)) {
                    set_error(UnixReplayError::InvalidResponse,
                              "Unix replay returned a non-event frame");
                    close();
                    return std::nullopt;
                }
                if (result.frames.size() >= response->replay_frame_count) {
                    set_error(UnixReplayError::InvalidResponse,
                              "Unix replay returned too many event frames");
                    close();
                    return std::nullopt;
                }
                try {
                    result.frames.emplace_back(
                        input_.begin(), input_.begin() +
                            static_cast<std::ptrdiff_t>(decoded.consumed));
                } catch (const std::bad_alloc&) {
                    set_error(UnixReplayError::Backpressure,
                              "Unix replay frame allocation failed");
                    close();
                    return std::nullopt;
                }
            }
            input_.erase(input_.begin(), input_.begin() +
                                      static_cast<std::ptrdiff_t>(decoded.consumed));
            if (response && result.frames.size() == response->replay_frame_count)
                break;
        }
        if (response && result.frames.size() == response->replay_frame_count) {
            const core::interpretation::InterpretationReplayValidator validator({
                config_.maximum_response_bytes /
                    ProtocolCodec::frame_header_size,
                config_.maximum_response_bytes});
            const auto validation = validator.validate(
                request.request_id, request.last_kinetic_sequence,
                result.response, result.frames);
            if (!validation && validation.error !=
                                   core::interpretation::ReplayBatchError::Unavailable) {
                set_error(UnixReplayError::InvalidResponse,
                          "Unix replay transaction failed batch validation");
                close();
                return std::nullopt;
            }
            close();
            return result;
        }
        if (!wait(POLLIN, deadline)) {
            close();
            return std::nullopt;
        }
        const auto received = ::recv(fd_, bytes.data(), bytes.size(), MSG_DONTWAIT);
        if (received == 0) {
            set_error(UnixReplayError::PeerClosed, "Unix replay server disconnected");
            close();
            return std::nullopt;
        }
        if (received < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) continue;
            set_error(UnixReplayError::Io, "Unix replay response read failed");
            close();
            return std::nullopt;
        }
        if (input_.size() + static_cast<std::size_t>(received) >
            config_.maximum_response_bytes) {
            set_error(UnixReplayError::Backpressure,
                      "Unix replay response exceeds configured bound");
            close();
            return std::nullopt;
        }
        try {
            input_.insert(input_.end(), bytes.begin(),
                          bytes.begin() + static_cast<std::ptrdiff_t>(received));
        } catch (const std::bad_alloc&) {
            set_error(UnixReplayError::Backpressure,
                      "Unix replay response allocation failed");
            close();
            return std::nullopt;
        }
    }
}

void UnixInterpretationReplayClient::close() noexcept {
    if (fd_ != -1) {
        ::close(fd_);
        fd_ = -1;
    }
    input_.clear();
}

}  // namespace net
