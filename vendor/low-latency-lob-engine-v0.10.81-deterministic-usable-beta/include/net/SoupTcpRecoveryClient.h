#ifndef NET_SOUP_TCP_RECOVERY_CLIENT_H
#define NET_SOUP_TCP_RECOVERY_CLIENT_H

#include <cstddef>
#include <cstdint>
#include <string>
#include "net/SequenceTracker.h"

namespace net {

// Synchronous SoupTCP recovery client. It is intentionally used only on the
// exceptional gap path: the normal MoldUDP hot path never opens a socket or
// performs TCP I/O. A production feed handler may run this object on a
// recovery/control thread and publish the recovered messages through the same
// ReplayMessageHandler.
class SoupTcpRecoveryClient final : public IGapRecoveryClient {
public:
    struct Config {
        std::string host;
        uint16_t port = 0;
        std::string username;
        std::string password;
        uint32_t connect_timeout_ms = 2000;
        uint32_t read_timeout_ms = 2000;
    };

    explicit SoupTcpRecoveryClient(Config config);
    ~SoupTcpRecoveryClient() override;

    SoupTcpRecoveryClient(const SoupTcpRecoveryClient&) = delete;
    SoupTcpRecoveryClient& operator=(const SoupTcpRecoveryClient&) = delete;

    bool request_replay(std::string_view session, uint64_t from_seq,
                        uint64_t count,
                        const ReplayMessageHandler& handler) override;

    void close() noexcept;
    const std::string& last_error() const noexcept { return last_error_; }

private:
    bool connect_and_login(std::string_view session, uint64_t from_seq);
    bool send_packet(const uint8_t* payload, uint16_t length);
    bool read_packet(std::string& payload);
    bool read_exact(void* destination, std::size_t length);
    bool send_all(const void* source, std::size_t length);
    bool parse_login_accepted(const std::string& payload, uint64_t& next_sequence);
    void fail(const char* message);

    Config config_;
    int fd_ = -1;
    std::string last_error_;
};

} // namespace net

#endif
