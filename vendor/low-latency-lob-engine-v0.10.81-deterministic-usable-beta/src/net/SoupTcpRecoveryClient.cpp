#include "net/SoupTcpRecoveryClient.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstring>
#include <utility>

#ifndef _WIN32
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace net {

SoupTcpRecoveryClient::SoupTcpRecoveryClient(Config config)
    : config_(std::move(config)) {}

SoupTcpRecoveryClient::~SoupTcpRecoveryClient() {
    close();
}

void SoupTcpRecoveryClient::fail(const char* message) {
    last_error_ = message;
}

void SoupTcpRecoveryClient::close() noexcept {
#ifndef _WIN32
    if (fd_ != -1) {
        ::shutdown(fd_, SHUT_RDWR);
        ::close(fd_);
        fd_ = -1;
    }
#else
    fd_ = -1;
#endif
}

bool SoupTcpRecoveryClient::send_all(const void* source, std::size_t length) {
#ifdef _WIN32
    (void)source; (void)length;
    fail("SoupTCP is not implemented for Windows in this build");
    return false;
#else
    const auto* bytes = static_cast<const uint8_t*>(source);
    while (length != 0) {
        const ssize_t sent = ::send(fd_, bytes, length, MSG_NOSIGNAL);
        if (sent <= 0) {
            fail("SoupTCP send failed");
            return false;
        }
        bytes += sent;
        length -= static_cast<std::size_t>(sent);
    }
    return true;
#endif
}

bool SoupTcpRecoveryClient::read_exact(void* destination, std::size_t length) {
#ifdef _WIN32
    (void)destination; (void)length;
    fail("SoupTCP is not implemented for Windows in this build");
    return false;
#else
    auto* bytes = static_cast<uint8_t*>(destination);
    while (length != 0) {
        const ssize_t received = ::recv(fd_, bytes, length, 0);
        if (received <= 0) {
            fail("SoupTCP connection closed while reading");
            return false;
        }
        bytes += received;
        length -= static_cast<std::size_t>(received);
    }
    return true;
#endif
}

bool SoupTcpRecoveryClient::send_packet(const uint8_t* payload, uint16_t length) {
    const uint16_t network_length = static_cast<uint16_t>((length >> 8) | (length << 8));
    return send_all(&network_length, sizeof(network_length)) && send_all(payload, length);
}

bool SoupTcpRecoveryClient::read_packet(std::string& payload) {
    uint16_t network_length = 0;
    if (!read_exact(&network_length, sizeof(network_length))) return false;
    const uint16_t length = static_cast<uint16_t>((network_length >> 8) | (network_length << 8));
    if (length == 0) {
        fail("Invalid SoupTCP packet length");
        return false;
    }
    payload.resize(length);
    return read_exact(payload.data(), length);
}

bool SoupTcpRecoveryClient::parse_login_accepted(const std::string& payload,
                                                 uint64_t& next_sequence) {
    if (payload.size() != 22 || payload[0] != 'A' || payload.back() != '\n') {
        fail("Invalid SoupTCP login response");
        return false;
    }
    const char* first = payload.data() + 11;
    const char* last = first + 10;
    while (first != last && *first == ' ') ++first;
    const auto parsed = std::from_chars(first, last, next_sequence);
    if (parsed.ec != std::errc{} || parsed.ptr != last) {
        fail("Invalid SoupTCP accepted sequence");
        return false;
    }
    return true;
}

bool SoupTcpRecoveryClient::connect_and_login(std::string_view session,
                                              uint64_t from_seq) {
#ifdef _WIN32
    (void)session; (void)from_seq;
    fail("SoupTCP is not implemented for Windows in this build");
    return false;
#else
    close();
    if (config_.host.empty() || config_.port == 0 || config_.username.size() > 6 ||
        config_.password.size() > 10 || session.size() > 10) {
        fail("Invalid SoupTCP configuration");
        return false;
    }

    addrinfo hints{};
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_family = AF_UNSPEC;
    addrinfo* result = nullptr;
    const std::string service = std::to_string(config_.port);
    if (::getaddrinfo(config_.host.c_str(), service.c_str(), &hints, &result) != 0) {
        fail("SoupTCP address resolution failed");
        return false;
    }

    for (addrinfo* item = result; item != nullptr; item = item->ai_next) {
        fd_ = ::socket(item->ai_family, item->ai_socktype, item->ai_protocol);
        if (fd_ == -1) continue;
        const int original_flags = ::fcntl(fd_, F_GETFL, 0);
        if (original_flags == -1 || ::fcntl(fd_, F_SETFL, original_flags | O_NONBLOCK) == -1) {
            ::close(fd_);
            fd_ = -1;
            continue;
        }
        const int connect_result = ::connect(fd_, item->ai_addr, item->ai_addrlen);
        bool connected = connect_result == 0;
        if (!connected && errno == EINPROGRESS) {
            pollfd descriptor{fd_, POLLOUT, 0};
            const int wait_result = ::poll(&descriptor, 1,
                                           static_cast<int>(config_.connect_timeout_ms));
            int socket_error = 0;
            socklen_t error_size = sizeof(socket_error);
            connected = wait_result > 0 &&
                        ::getsockopt(fd_, SOL_SOCKET, SO_ERROR, &socket_error, &error_size) == 0 &&
                        socket_error == 0;
        }
        if (connected && ::fcntl(fd_, F_SETFL, original_flags) == 0) break;
        ::close(fd_);
        fd_ = -1;
    }
    ::freeaddrinfo(result);
    if (fd_ == -1) {
        fail("SoupTCP connection failed");
        return false;
    }

    timeval timeout{};
    timeout.tv_sec = static_cast<time_t>(config_.read_timeout_ms / 1000);
    timeout.tv_usec = static_cast<suseconds_t>((config_.read_timeout_ms % 1000) * 1000);
    ::setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    ::setsockopt(fd_, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));

    std::array<uint8_t, 38> login{};
    login[0] = 'L';
    std::fill(login.begin() + 1, login.begin() + 7, ' ');
    std::copy(config_.username.begin(), config_.username.end(), login.begin() + 1);
    std::fill(login.begin() + 7, login.begin() + 17, ' ');
    std::copy(config_.password.begin(), config_.password.end(), login.begin() + 7);
    std::fill(login.begin() + 17, login.begin() + 27, ' ');
    std::copy(session.begin(), session.end(), login.begin() + 17);
    const std::string sequence = std::to_string(from_seq);
    std::fill(login.begin() + 27, login.begin() + 37, ' ');
    const std::size_t sequence_start = 37 - std::min<std::size_t>(10, sequence.size());
    std::copy(sequence.end() - std::min<std::size_t>(10, sequence.size()),
              sequence.end(), login.begin() + sequence_start);
    login[37] = '\n';
    return send_packet(login.data(), static_cast<uint16_t>(login.size()));
#endif
}

bool SoupTcpRecoveryClient::request_replay(std::string_view session, uint64_t from_seq,
                                           uint64_t count,
                                           const ReplayMessageHandler& handler) {
    if (count == 0 || !handler || !connect_and_login(session, from_seq)) return false;

    std::string payload;
    uint64_t next_sequence = 0;
    for (;;) {
        if (!read_packet(payload)) return false;
        if (payload.empty()) return false;
        if (payload[0] == '+') continue; // Debug packet.
        if (payload[0] == 'H') {
            const uint8_t heartbeat[2] = {'R', '\n'};
            if (!send_packet(heartbeat, sizeof(heartbeat))) return false;
            continue;
        }
        if (payload[0] == 'J') {
            fail("SoupTCP login rejected");
            return false;
        }
        if (payload[0] != 'A') break;
        if (!parse_login_accepted(payload, next_sequence)) return false;
        if (next_sequence != from_seq) {
            fail("SoupTCP server returned an unexpected sequence");
            return false;
        }
        break;
    }

    uint64_t delivered = 0;
    while (delivered < count) {
        if (!read_packet(payload)) return false;
        if (payload.empty()) return false;
        if (payload[0] == '+') continue;
        if (payload[0] == 'H') {
            const uint8_t heartbeat[2] = {'R', '\n'};
            if (!send_packet(heartbeat, sizeof(heartbeat))) return false;
            continue;
        }
        if (payload[0] != 'S' || payload.back() != '\n') {
            fail("Unexpected SoupTCP replay packet");
            return false;
        }
        const uint16_t message_length = static_cast<uint16_t>(payload.size() - 2);
        if (message_length == 0) {
            fail("SoupTCP session ended before replay completed");
            return false;
        }
        if (!handler(next_sequence++,
                     reinterpret_cast<const uint8_t*>(payload.data() + 1),
                     message_length)) {
            fail("Recovered message delivery was rejected");
            return false;
        }
        ++delivered;
    }
    close();
    return true;
}

} // namespace net
