#ifndef NET_MULTICAST_RECEIVER_H
#define NET_MULTICAST_RECEIVER_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

namespace net {

class MulticastReceiver final {
public:
    using PacketHandler = std::function<void(const uint8_t*, uint32_t)>;
    using Heartbeat = std::function<void()>;
    using ControlHandler = std::function<void()>;

    struct Config {
        std::string group;
        uint16_t port = 0;
        std::string interface;
        std::size_t receive_buffer_bytes = 16u * 1024u * 1024u;
        std::string source_address;
        uint16_t source_port = 0;
        std::uint32_t idle_poll_timeout_ms = 250;
    };

    explicit MulticastReceiver(Config config);
    ~MulticastReceiver();

    MulticastReceiver(const MulticastReceiver&) = delete;
    MulticastReceiver& operator=(const MulticastReceiver&) = delete;

    bool open();
    void run(std::atomic_bool& stop_requested, const PacketHandler& handler,
             const Heartbeat& heartbeat = {},
             const ControlHandler& control = {});
    void close() noexcept;
    bool is_open() const noexcept { return fd_ != -1; }
    const std::string& last_error() const noexcept { return last_error_; }
    std::uint64_t filtered_packets() const noexcept { return filtered_packets_; }

private:
    Config config_;
    int fd_ = -1;
    std::string last_error_;
    std::uint32_t expected_source_address_ = 0;
    bool filter_source_address_ = false;
    std::uint64_t filtered_packets_ = 0;
};

} // namespace net

#endif
