#include "net/MulticastReceiver.h"

#include <cerrno>
#include <array>
#include <cstring>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <utility>

#include <arpa/inet.h>

namespace net {

MulticastReceiver::MulticastReceiver(Config config) : config_(std::move(config)) {}

MulticastReceiver::~MulticastReceiver() { close(); }

bool MulticastReceiver::open() {
    close();
    filtered_packets_ = 0;
    filter_source_address_ = false;
    in_addr group_address{};
    if (::inet_pton(AF_INET, config_.group.c_str(), &group_address) != 1) {
        last_error_ = "invalid multicast IPv4 address";
        return false;
    }
    if (!IN_MULTICAST(ntohl(group_address.s_addr)) || config_.port == 0) {
        last_error_ = "group must be multicast and port must be non-zero";
        return false;
    }
    if (!config_.source_address.empty()) {
        in_addr source{};
        if (::inet_pton(AF_INET, config_.source_address.c_str(), &source) != 1) {
            last_error_ = "invalid source IPv4 address";
            return false;
        }
        expected_source_address_ = source.s_addr;
        filter_source_address_ = true;
    }

    fd_ = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (fd_ == -1) { last_error_ = std::strerror(errno); return false; }
    int reuse = 1;
    if (::setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) != 0) {
        last_error_ = "SO_REUSEADDR failed"; close(); return false;
    }
    const int receive_buffer = static_cast<int>(config_.receive_buffer_bytes);
    (void)::setsockopt(fd_, SOL_SOCKET, SO_RCVBUF, &receive_buffer, sizeof(receive_buffer));

    sockaddr_in bind_address{};
    bind_address.sin_family = AF_INET;
    bind_address.sin_port = htons(config_.port);
    bind_address.sin_addr.s_addr = htonl(INADDR_ANY);
    if (::bind(fd_, reinterpret_cast<const sockaddr*>(&bind_address), sizeof(bind_address)) != 0) {
        last_error_ = "multicast bind failed"; close(); return false;
    }

    ip_mreq membership{};
    membership.imr_multiaddr = group_address;
    membership.imr_interface.s_addr = htonl(INADDR_ANY);
    if (!config_.interface.empty()) {
        in_addr interface_address{};
        if (::inet_pton(AF_INET, config_.interface.c_str(), &interface_address) == 1) {
            membership.imr_interface = interface_address;
        } else {
            const unsigned index = ::if_nametoindex(config_.interface.c_str());
            if (index == 0) { last_error_ = "unknown multicast interface"; close(); return false; }
#if defined(__APPLE__) || defined(__linux__)
            (void)::setsockopt(fd_, IPPROTO_IP, IP_MULTICAST_IF, &index, sizeof(index));
#endif
        }
    }
    if (::setsockopt(fd_, IPPROTO_IP, IP_ADD_MEMBERSHIP, &membership, sizeof(membership)) != 0) {
        last_error_ = "IP_ADD_MEMBERSHIP failed"; close(); return false;
    }

    timeval timeout{};
    const std::uint32_t timeout_ms =
        config_.idle_poll_timeout_ms == 0 ? 1 : config_.idle_poll_timeout_ms;
    timeout.tv_sec = static_cast<decltype(timeout.tv_sec)>(timeout_ms / 1000);
    timeout.tv_usec = static_cast<decltype(timeout.tv_usec)>(
        (timeout_ms % 1000) * 1000);
    (void)::setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    return true;
}

void MulticastReceiver::run(std::atomic_bool& stop_requested, const PacketHandler& handler,
                           const Heartbeat& heartbeat,
                           const ControlHandler& control) {
    if (fd_ == -1 || !handler) return;
    std::array<uint8_t, 65536> buffer{};
    while (!stop_requested.load(std::memory_order_relaxed)) {
        if (heartbeat) heartbeat();
        if (control) control();
        if (stop_requested.load(std::memory_order_relaxed)) break;
        sockaddr_in source{};
        socklen_t source_length = sizeof(source);
        const ssize_t received = ::recvfrom(
            fd_, buffer.data(), buffer.size(), 0,
            reinterpret_cast<sockaddr*>(&source), &source_length);
        if (received > 0) {
            if ((filter_source_address_ &&
                 source.sin_addr.s_addr != expected_source_address_) ||
                (config_.source_port != 0 &&
                 ntohs(source.sin_port) != config_.source_port)) {
                ++filtered_packets_;
                continue;
            }
            handler(buffer.data(), static_cast<uint32_t>(received));
            continue;
        }
        if (received == -1 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) continue;
        if (received == -1 && errno == EBADF) break;
        if (received <= 0) break;
    }
}

void MulticastReceiver::close() noexcept {
    if (fd_ != -1) {
        ::close(fd_);
        fd_ = -1;
    }
}

} // namespace net
