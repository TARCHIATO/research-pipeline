#ifndef CORE_UDP_MULTICAST_PUBLISHER_H
#define CORE_UDP_MULTICAST_PUBLISHER_H

#include <cstdint>
#include <string>
#include "core/BookEvent.h"

// Low-latency multicast publisher for BookEvent distribution.
// Each event is emitted as an independent UDP payload using the shared wire format.
namespace core {

class UdpMulticastPublisher {
public:
    // Configure multicast destination and socket options.
    UdpMulticastPublisher(const std::string& group_ip, uint16_t port,
                           uint8_t ttl = 1, bool enable_loopback = false);
    ~UdpMulticastPublisher();

    UdpMulticastPublisher(const UdpMulticastPublisher&) = delete;
    UdpMulticastPublisher& operator=(const UdpMulticastPublisher&) = delete;

    bool is_open() const { return sock_ != -1; }

    // Send one BookEvent without blocking or retrying.
    bool send(const BookEvent& event) noexcept;

    uint64_t datagrams_sent() const { return datagrams_sent_; }
    uint64_t send_failures() const { return send_failures_; }

private:
    int sock_ = -1;
    uint64_t datagrams_sent_ = 0;
    uint64_t send_failures_ = 0;

    // Avoid exposing platform socket headers in dependent translation units.
    alignas(8) unsigned char addr_storage_[16];
};

} // namespace core

#endif