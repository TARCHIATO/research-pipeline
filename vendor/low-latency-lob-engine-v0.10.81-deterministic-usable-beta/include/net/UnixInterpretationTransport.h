#ifndef NET_UNIX_INTERPRETATION_TRANSPORT_H
#define NET_UNIX_INTERPRETATION_TRANSPORT_H

#include <cstddef>
#include <cstdint>
#include <deque>
#include <span>
#include <string>
#include <vector>

#include "core/InterpretationStreamDecoder.h"

namespace net {

enum class UnixTransportError : std::uint8_t {
    None,
    InvalidPath,
    AlreadyOpen,
    Socket,
    Bind,
    Permission,
    Listen,
    Accept,
    Connect,
    Io,
    PeerClosed,
    InvalidFrame,
    NoClient,
    Backpressure,
    Closed,
};

struct UnixInterpretationPublisherStats final {
    std::uint64_t frames_queued = 0;
    std::uint64_t frames_sent = 0;
    std::uint64_t bytes_sent = 0;
    std::uint64_t clients_accepted = 0;
    std::uint64_t clients_closed = 0;
    std::uint64_t no_client_drops = 0;
    std::uint64_t backpressure_disconnects = 0;
};

// Private local publisher. It intentionally supports one client in this lot;
// the bounded queue and session boundary are kept explicit for a later
// multi-client fan-out implementation.
class UnixInterpretationPublisher final {
public:
    struct Config final {
        std::string path;
        std::uint32_t socket_mode = 0600;
        std::size_t maximum_pending_bytes = 8u * 1024u * 1024u;
    };

    explicit UnixInterpretationPublisher(Config config);
    ~UnixInterpretationPublisher();

    UnixInterpretationPublisher(const UnixInterpretationPublisher&) = delete;
    UnixInterpretationPublisher& operator=(
        const UnixInterpretationPublisher&) = delete;

    [[nodiscard]] bool open();
    // Accepts a waiting client and flushes queued frames without blocking.
    [[nodiscard]] bool service();
    // Queues exactly one complete, valid protocol frame. It never waits for
    // socket capacity; a full queue disconnects the client.
    [[nodiscard]] bool publish(std::span<const std::uint8_t> frame);
    void close() noexcept;

    [[nodiscard]] bool is_open() const noexcept { return listener_fd_ != -1; }
    [[nodiscard]] bool client_connected() const noexcept {
        return client_fd_ != -1;
    }
    [[nodiscard]] std::size_t pending_bytes() const noexcept {
        return pending_bytes_;
    }
    [[nodiscard]] const std::string& last_error() const noexcept {
        return last_error_;
    }
    [[nodiscard]] UnixTransportError last_error_code() const noexcept {
        return last_error_code_;
    }
    [[nodiscard]] const UnixInterpretationPublisherStats& stats() const noexcept {
        return stats_;
    }

private:
    struct PendingFrame final {
        std::vector<std::uint8_t> bytes;
        std::size_t offset = 0;
    };

    bool set_nonblocking(int fd) noexcept;
    bool accept_client() noexcept;
    bool flush_client() noexcept;
    void close_client() noexcept;
    void set_error(UnixTransportError code, const char* message) noexcept;

    Config config_;
    int listener_fd_ = -1;
    int client_fd_ = -1;
    bool owns_socket_path_ = false;
    std::string last_error_;
    UnixTransportError last_error_code_ = UnixTransportError::None;
    std::deque<PendingFrame> pending_;
    std::size_t pending_bytes_ = 0;
    UnixInterpretationPublisherStats stats_{};
};

// Client-side local stream endpoint. Its decoder remains transport-neutral and
// is exposed for status inspection and future authenticated transports.
class UnixInterpretationClient final {
public:
    struct Config final {
        std::string path;
        core::interpretation::InterpretationStreamDecoder::Config decoder{};
    };

    explicit UnixInterpretationClient(Config config);
    ~UnixInterpretationClient();

    UnixInterpretationClient(const UnixInterpretationClient&) = delete;
    UnixInterpretationClient& operator=(const UnixInterpretationClient&) = delete;

    [[nodiscard]] bool connect();
    [[nodiscard]] core::interpretation::StreamConsumeResult poll(
        std::uint32_t timeout_ms = 0);
    void close() noexcept;

    [[nodiscard]] bool is_open() const noexcept { return fd_ != -1; }
    [[nodiscard]] const std::string& last_error() const noexcept {
        return last_error_;
    }
    [[nodiscard]] UnixTransportError last_error_code() const noexcept {
        return last_error_code_;
    }
    [[nodiscard]] const core::interpretation::InterpretationStreamDecoder&
    decoder() const noexcept { return decoder_; }
    [[nodiscard]] core::interpretation::InterpretationStreamDecoder&
    decoder() noexcept { return decoder_; }

private:
    bool set_nonblocking(int fd) noexcept;
    void set_error(UnixTransportError code, const char* message) noexcept;

    Config config_;
    int fd_ = -1;
    std::string last_error_;
    UnixTransportError last_error_code_ = UnixTransportError::None;
    core::interpretation::InterpretationStreamDecoder decoder_;
};

}  // namespace net

#endif
