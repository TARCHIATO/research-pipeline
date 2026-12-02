#include "core/UdpMulticastPublisher.h"

#include <cstring>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#endif

namespace core {

UdpMulticastPublisher::UdpMulticastPublisher(const std::string& group_ip, uint16_t port,
                                               uint8_t ttl, bool enable_loopback) {
    static_assert(sizeof(sockaddr_in) <= sizeof(addr_storage_), "addr_storage_ too small for sockaddr_in");

#ifdef _WIN32
    // Assumes process-wide WSAStartup() has already been performed.
    sock_ = static_cast<int>(socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP));
#else
    sock_ = socket(AF_INET, SOCK_DGRAM, 0);
#endif
    if (sock_ < 0) return;

    // Restrict multicast propagation to the configured network scope.
    setsockopt(sock_, IPPROTO_IP, IP_MULTICAST_TTL,
               reinterpret_cast<const char*>(&ttl), sizeof(ttl));

    unsigned char loop = enable_loopback ? 1 : 0;
    setsockopt(sock_, IPPROTO_IP, IP_MULTICAST_LOOP,
               reinterpret_cast<const char*>(&loop), sizeof(loop));

    auto* addr = reinterpret_cast<sockaddr_in*>(addr_storage_);
    std::memset(addr, 0, sizeof(sockaddr_in));
    addr->sin_family = AF_INET;
    addr->sin_port = htons(port);

    if (inet_pton(AF_INET, group_ip.c_str(), &addr->sin_addr) != 1) {
        // Invalid multicast endpoint; subsequent sends will fail deterministically.
    }
}

UdpMulticastPublisher::~UdpMulticastPublisher() {
    if (sock_ != -1) {
#ifdef _WIN32
        closesocket(sock_);
#else
        ::close(sock_);
#endif
    }
}

bool UdpMulticastPublisher::send(const BookEvent& event) noexcept {
    if (sock_ == -1) [[unlikely]] {
        ++send_failures_;
        return false;
    }

    const auto* addr = reinterpret_cast<const sockaddr_in*>(addr_storage_);

#ifdef _WIN32
    int flags = 0;
#else
    // Never block the publication path on socket buffer availability.
    int flags = MSG_DONTWAIT;
#endif

    auto sent = ::sendto(sock_, reinterpret_cast<const char*>(&event), sizeof(event), flags,
                         reinterpret_cast<const sockaddr*>(addr), sizeof(sockaddr_in));

    if (sent < 0 || static_cast<std::size_t>(sent) != sizeof(event)) [[unlikely]] {
        ++send_failures_;
        return false;
    }

    ++datagrams_sent_;
    return true;
}

}